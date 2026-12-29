// src/screens/docs/DocsScreen_Pages_Trading.cpp
//
// Trading and quant analytics docs pages: Crypto Trading, Crypto Center,
// Equity Trading, F&O, Paper/Algo Trading, Backtesting, Trade Journal, Equity
// Research, Surface Analytics, Derivatives, Portfolio, M&A Analytics, AI Quant
// Lab, QuantLib, AI Chat, Agent Config, Alpha Arena.
//
// Every tab, button and number named here is one the screen really has:
// check the screen before adding a claim, and leave out what may change by
// itself.
//
// Part of the partial-class split of DocsScreen.cpp.

#include "screens/docs/DocsScreen.h"
#include "screens/docs/DocsScreen_internal.h"
#include "ui/theme/Theme.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

namespace fincept::screens {

QWidget* DocsScreen::page_crypto_trading() {
    return make_page(
        tr("CRYPTO TRADING"), tr("Multi-exchange crypto trading terminal"),
        {
            {tr("OVERVIEW"), tr("Chart, order book, order entry and watchlist for crypto exchanges with live prices. "
                                "It starts on PAPER with 100,000 USD of play money for each exchange; no account is "
                                "needed. Going LIVE needs the API keys of your exchange and asks for confirmation.")},
            {tr("SUPPORTED EXCHANGES"),
             tr("Binance, Bybit, OKX, Coinbase, Kraken, Bitget, Gate, KuCoin, MEXC, HTX, Crypto.com, BingX, Bitfinex "
                "and Hyperliquid (perpetuals)")},
            {tr("ORDERS"), tr("■  MARKET, LIMIT, STOP and STOP-LMT, with stop-loss and take-profit\n"
                              "■  RISK and SET SIZE — the order size that loses no more than you allow at the "
                              "stop-loss\n"
                              "■  SPREAD OVER — one order split over several limit prices\n"
                              "■  LEVERAGE, MARGIN MODE and Reduce only for perpetuals")},
            {tr("PANELS BELOW THE CHART"),
             tr("■  POSITIONS, ORDERS, HISTORY, MY TRADES and FEES — your account\n"
                "■  T&S and DEPTH — trades as they happen, and the order book as a curve\n"
                "■  FLOW — what a trade would cost now, and whether buyers or sellers move the price\n"
                "■  FUNDING — funding rates across the exchange's perpetuals\n"
                "■  MARKET and STATS")},
        });
}

QWidget* DocsScreen::page_crypto_center() {
    return make_page(
        tr("CRYPTO CENTER"), tr("Solana wallet with holdings, swaps and activity"),
        {
            {tr("OVERVIEW"),
             tr("Crypto Center works with your Solana wallet. Press CONNECT WALLET; a holdings bar then "
                "stays visible above the tabs. HOME, TRADE and ACTIVITY need the wallet connected.")},
            {tr("TABS"), tr("■  HOME — holdings and token overview\n"
                            "■  TRADE — swap SOL and $FNCPT\n"
                            "■  ACTIVITY — swaps and transfers of this wallet, with links to Solscan\n"
                            "■  SETTINGS — mode, data-provider key, slippage, and a filter that hides unverified "
                            "tokens\n"
                            "■  STAKE, MARKETS and ROADMAP — staking is not live yet, and MARKETS shows samples you "
                            "cannot trade")},
            {tr("SAFETY"), tr("■  Wallet actions open a confirmation summary before anything is signed — read it\n"
                              "■  If the connection is not completed the screen tells you why and stays disconnected")},
        });
}

QWidget* DocsScreen::page_equity_trading() {
    return make_page(
        tr("EQUITY TRADING"), tr("Multi-account broker trading terminal"),
        {
            {tr("OVERVIEW"), tr("Trade shares, funds and derivatives through one or several broker accounts at once, "
                                "each on PAPER or LIVE. Without a broker you can start right away on the built-in "
                                "account Paper (delayed prices), also with ETFs, currencies, crypto and futures.")},
            {tr("CONNECTING A BROKER"),
             tr("■  Click ACCOUNTS to add a broker account, enter its API credentials (or complete the broker's "
                "sign-in) and press CONNECT\n"
                "■  TOKEN EXPIRED means the broker session needs renewing — click ACCOUNTS again\n"
                "■  India: Zerodha, Angel One, Upstox, Fyers, Dhan, Groww, Kotak, ICICI Direct, 5paisa, IIFL, Motilal "
                "Oswal, Alice Blue, Shoonya, Samco, Flattrade, Paytm Money and Tradejini\n"
                "■  Elsewhere: Interactive Brokers, Alpaca, Tradier, Saxo Bank, and MetaTrader 4 and 5")},
            {tr("PANELS"), tr("■  Ticker bar and symbol search (Ctrl+Shift+F focuses the symbol box), watchlist, chart "
                              "and order book\n"
                              "■  Order entry — a form that offers what your broker supports, with BASKETS and + "
                              "OPTIONS STRATEGY\n"
                              "■  Below: POSITIONS, HOLDINGS, ORDERS, FILLS, FUNDS, STATS and TRIGGERS; for US markets "
                              "also TIME & SALES, AUCTIONS and CALENDAR")},
            {tr("SEVERAL ACCOUNTS"),
             tr("■  ALL ACCOUNTS — positions and holdings of every connected account together\n"
                "■  ALL beside BUY and SELL — the same order on every account you tick\n"
                "■  REPLICATE → PAPER — copies the holdings of a broker account into a paper account\n"
                "■  FEEDS — the state of each account's price stream")},
            {tr("SAFETY"), tr("■  RISK LIMITS for each account, and Order Approval: Semi-Auto, which keeps orders from "
                              "strategies and "
                              "agents waiting for your yes\n"
                              "■  TRIGGERS and STOP / TARGET watch the price and send the order when it is reached\n"
                              "■  CANCEL ALL ORDERS cancels the pending orders of the account in front, after asking")},
            {tr("SYMBOL LINKING"), tr("Click the coloured dot in the panel header to join a link group: picking a "
                                      "symbol in a linked Watchlist, News or Research panel loads it here.")},
        });
}

QWidget* DocsScreen::page_fno() {
    return make_page(
        tr("F&O"), tr("Option chains, strategies and open interest in eight tabs"),
        {
            {tr("OVERVIEW"), tr("F&O analyses index and stock options. India works through a connected Indian broker; "
                                "US options work without one, delayed and free, for analysis. Options of other "
                                "exchanges are in Derivatives.")},
            {tr("TABS"), tr("■  CHAIN — strikes with quotes, open interest and Greeks; the header shows the put/call "
                            "ratio, max pain and how high volatility is for this underlying\n"
                            "■  BUILDER — strategies of several legs from templates, with the payoff chart. TRADE ALL "
                            "sends all legs, on paper or live, after a review\n"
                            "■  OI — open-interest build-up, max pain, intraday and multi-strike open interest\n"
                            "■  VOLATILITY — expected move, skew, term structure, IV rank and gamma exposure\n"
                            "■  MULTI-STRADDLE — straddle premiums side by side\n"
                            "■  FII / DII — institutional flows in India\n"
                            "■  SCREENER — finds strikes of the loaded chain by volatility, distance and open "
                            "interest\n"
                            "■  POSITIONS — paper positions, orders and trades of all paper accounts")},
            {tr("SYMBOL LINKING"), tr("F&O joins colour link groups, so the underlying follows the linked panels.")},
        });
}

QWidget* DocsScreen::page_paper_trading() {
    return make_page(
        tr("PAPER TRADING"), tr("Trade with play money at real prices"),
        {
            {tr("WHERE TO FIND IT"),
             tr("■  Equity Trading — the built-in account Paper (delayed prices) needs no broker. A connected broker "
                "adds a paper account with its live prices\n"
                "■  Crypto Trading — PAPER is the starting mode, with one account for each exchange\n"
                "■  F&O — options and strategies of several legs\n"
                "■  Algo Trading — strategies trade in a book of their own, or in your paper account")},
            {tr("KEY FEATURES"),
             tr("■  Market, limit, stop and stop-limit orders, with stop-loss and take-profit\n"
                "■  In many countries the exchange's lot sizes, price steps, daily price limits and taxes apply\n"
                "■  Positions, orders and history are kept between sessions\n"
                "■  Paper account settings changes the balance and the currency")},
            {tr("WHAT IT CANNOT SHOW"), tr("Without a broker the prices are delayed, and a paper order never moves the "
                                           "market. Real fills, above all of large orders, are often worse.")},
            {tr("REAL-WORLD USAGE"), tr("■  Strategy testing: Validate a new strategy without risking capital\n"
                                        "■  Learning: Understand order types, market mechanics, P&L calculation\n"
                                        "■  Confidence building: Track your paper P&L before going live\n"
                                        "■  Backtesting comparison: Compare paper results with backtest predictions")},
        });
}

QWidget* DocsScreen::page_algo_trading() {
    return make_page(
        tr("ALGO TRADING"), tr("Build a strategy, find symbols for it, and let it trade"),
        {
            {tr("OVERVIEW"), tr("A strategy here is a set of rules on indicators for entering and leaving one symbol. "
                                "Build your own or start from the library, test it, run it on paper, and go live when "
                                "you trust it. It runs while the terminal is open.")},
            {tr("TABS"), tr("■  BUILDER — entry and exit rules, stop-loss and take-profit, templates, and OPTIMISE SL "
                            "/ TP\n"
                            "■  STRATEGIES — the library and your own strategies\n"
                            "■  SCANNER — which symbols of a list meet the rules now\n"
                            "■  ALERTS — watches rules in the background and tells you\n"
                            "■  DASHBOARD — running and stopped deployments, their result, log and a comparison with "
                            "the backtest\n"
                            "■  UNIVERSE — a strategy over a whole exchange; needs a broker's price stream")},
            {tr("DEPLOYING A STRATEGY"),
             tr("■  Paper needs no broker: Prices from offers Public prices, no broker. They are renewed about every "
                "30 seconds and some exchanges are 15 minutes late. Option strategies need a broker\n"
                "■  Trade in the paper account uses the cash and fees of your paper account; otherwise the deployment "
                "keeps a book of its own\n"
                "■  Symbols takes several, separated by commas: each gets a deployment of its own\n"
                "■  Size of an entry — a fixed quantity, an amount, a share of the capital, or the share you accept to "
                "lose at the stop-loss\n"
                "■  DEPLOY AGAIN restarts a stopped deployment")},
            {tr("RISK LIMITS"), tr("Each deployment has a largest order value, a largest daily loss, a largest "
                                   "drawdown, a number of trades a day and an entry window. Live needs a connected "
                                   "broker.")},
        });
}

QWidget* DocsScreen::page_backtesting() {
    return make_page(
        tr("BACKTESTING"), tr("Historical strategy testing with your own costs and data"),
        {
            {tr("OVERVIEW"),
             tr("The Backtesting screen lets you test trading strategies against historical data "
                "with the engines installed here, and shows the results with their costs, risk and trades.")},
            {tr("ENGINES"), tr("■  VectorBT — many parameter combinations at once\n"
                               "■  Backtesting.py — one strategy, bar by bar\n"
                               "■  Zipline — event-driven, with its own market calendar\n"
                               "■  BT — portfolios that rebalance on a schedule\n"
                               "■  Fincept — a large strategy library; strategies it cannot run yet are marked")},
            {tr("KEY METRICS"), tr("■  Total Return, CAGR, Max Drawdown\n"
                                   "■  Sharpe Ratio, Sortino Ratio, Calmar Ratio\n"
                                   "■  Win Rate, Profit Factor, Average Win/Loss\n"
                                   "■  Trade count, Average holding period\n"
                                   "■  Equity curve, Drawdown chart, Trade distribution")},
            {tr("CAN YOU TRUST THE RESULT?"),
             tr("■  SKILL OR LUCK — how often chance alone would do as well\n"
                "■  OPTIMISE, WALK-FWD and MONTE CARLO — overfitting, untouched data and other orders of the same "
                "trades\n"
                "■  COSTS and ASSUMPTIONS — what fees take, and what the test leaves out\n"
                "■  RUNS keeps every test; COMPARE sets two to six side by side")},
            {tr("FROM TEST TO PAPER"), tr("PAPER TRADE deploys the strategy of the run on screen in Algo Trading, on "
                                          "paper. It works for strategies whose rules can be written exactly as algo "
                                          "rules; for the others it says why not.")},
        });
}

QWidget* DocsScreen::page_trade_journal() {
    return make_page(
        tr("TRADE JOURNAL"), tr("What you traded, why, and what it earned"),
        {
            {tr("OVERVIEW"), tr("The Trade Journal records every execution of your broker accounts and builds the "
                                "trades from them. LIVE and PAPER are two separate books, and amounts in different "
                                "currencies are never added together.")},
            {tr("VIEWS"), tr("■  TRADES — every trade with your notes, setup and tags\n"
                             "■  CALENDAR — the result of each day\n"
                             "■  REPORTS — results by setup, symbol, weekday and more\n"
                             "■  EXECUTION — how much better or worse your orders were filled than the market price\n"
                             "■  CURVE — the running result")},
            {tr("KEY FIGURES"), tr("Net result after charges, winning trades, average win and loss, profit factor, "
                                   "deepest fall, losing run, time held and slippage.")},
            {tr("FILLING IT"), tr("■  Connected accounts are read by themselves; REFRESH asks the brokers now\n"
                                  "■  IMPORT adds a broker's trade history, or one execution by hand\n"
                                  "■  BROKERAGE — what your broker takes, for costs it does not report\n"
                                  "■  EXPORT saves what is shown as CSV")},
        });
}

// ============================================================================
// Research & Analytics
// ============================================================================

QWidget* DocsScreen::page_equity_research() {
    return make_page(
        tr("EQUITY RESEARCH"), tr("Everything about one company"),
        {
            {tr("OVERVIEW"),
             tr("Search a company by name or symbol, on any exchange the terminal has data for. The tabs go from the "
                "overview through the accounts to what the shares may be worth.")},
            {tr("TABS"),
             tr("■  Overview — price, key figures, and where the return came from\n"
                "■  Financials — statements, ratios and quality, INCOME FLOW, peers, and COMPARE for two companies "
                "period by period\n"
                "■  Filings — US filings to read and search here, with what changed in a year; announcements of many "
                "other exchanges, which open in the browser\n"
                "■  Analysis, Technicals and Peers — strength against the country index and the sector, and seasons\n"
                "■  News and Sentiment\n"
                "■  Valuation, Dividends, Earnings, Options, Analyst and Ownership")},
            {tr("VALUATION"),
             tr("■  Models on free cash flow, dividends and residual income, with your own assumptions, and multiples "
                "against the past and the peers\n"
                "■  All estimates of the value side by side\n"
                "■  Keep a valuation with all its assumptions, compare it later, or export it to Excel with live "
                "formulas\n"
                "■  Add to report sends the tab on screen to the Report Builder")},
            {tr("REAL-WORLD USAGE"), tr("■  Due diligence before investing in a new position\n"
                                        "■  Quarterly earnings analysis and comparison to estimates\n"
                                        "■  Sector analysis with peer group comparison\n"
                                        "■  Valuation-driven investment thesis development")},
        });
}

QWidget* DocsScreen::page_surface_analytics() {
    return make_page(
        tr("SURFACE ANALYTICS"), tr("35 surfaces in seven groups, in 3D and as tables"),
        {
            {tr("OVERVIEW"), tr("A surface shows how a value depends on two others, for example volatility on strike "
                                "and expiry. Views: 3D, TABLE, LINE, and READ, which says in words what the surface "
                                "shows.")},
            {tr("SURFACES"),
             tr("■  Equity derivatives — implied and local volatility, skew, delta, gamma, vega, theta\n"
                "■  Fixed income — yield curve, forward rates, swaptions, caps and floors, bond spreads, OIS basis, "
                "real "
                "yields\n"
                "■  FX — volatility, forwards, cross-currency basis\n"
                "■  Credit — CDS spreads, rating transitions, recovery\n"
                "■  Commodities — forward curves, volatility, crack and crush spreads, contango\n"
                "■  Risk — correlation, principal components, VaR, stress, factors, liquidity, drawdown, beta, implied "
                "dividends\n"
                "■  Macro — inflation and rate path")},
            {tr("WHERE THE DATA COMES FROM"),
             tr("■  Option surfaces load a free delayed option chain by themselves\n"
                "■  Most others need a Databento key and FETCH, on daily data\n"
                "■  Some have no source yet and show synthetic samples. The banner SAMPLE DATA says so\n"
                "■  IMPORT CSV shows your own data, EXPORT CSV saves what is on screen")},
        });
}

QWidget* DocsScreen::page_derivatives() {
    return make_page(
        tr("DERIVATIVES PRICING"), tr("Price options, bonds, swaps and credit, and plan strategies"),
        {
            {tr("OVERVIEW"), tr("Derivatives prices instruments with a built-in engine on this computer and fills in "
                                "free, delayed market data where there is some.")},
            {tr("PAGES"),
             tr("■  PRICER — bonds, equity options, FX options, interest-rate swaps and credit default swaps, with "
                "their sensitivities\n"
                "■  CHAIN & VOL — option chains of the US and many other exchanges, with smile, term structure, "
                "surface, open interest and odds\n"
                "■  STRATEGY — more than 20 templates with payoff, probability and Greeks; strategies can be saved\n"
                "■  SCENARIOS — price and volatility grid, probability cone and stress cases\n"
                "■  CURVES — rates, key-rate risk, swaptions, bonds, futures and carry\n"
                "■  CREDIT — spreads and default probability\n"
                "■  BOOK — your saved positions with marks, result and Greeks")},
            {tr("OPTION MODELS"),
             tr("Black-Scholes-Merton, binomial tree, Barone-Adesi-Whaley, Black-76 and Bachelier; also digital, "
                "barrier, Asian and spread payoffs.")},
        });
}

QWidget* DocsScreen::page_portfolio() {
    return make_page(
        tr("PORTFOLIO"), tr("Your holdings, their risk, and decisions about them"),
        {
            {tr("OVERVIEW"), tr("Keep one or several portfolios with transactions, tax lots and a currency of their "
                                "own. The main page has the holdings, a map of them, the allocation, the performance "
                                "and the transaction history.")},
            {tr("ADDING HOLDINGS"), tr("■  Enter buys, sells and dividends by hand, or import a file\n"
                                       "■  IMPORT TO PORTFOLIO in Equity Trading takes over the holdings of a broker "
                                       "account")},
            {tr("DETAIL VIEWS"),
             tr("■  SECTORS and FUNDAMENTALS — what you own\n"
                "■  PERF/RISK, QUANTSTATS and RISK — returns, drawdowns, stress and WHAT-IF\n"
                "■  DECISIONS — your result against the same money in the benchmark, and whether it was skill or luck\n"
                "■  OPTIMIZE — efficient frontier, strategies, Black-Litterman and a backtest\n"
                "■  TAX LOTS and INCOME — open lots, realised gains, dividends received and expected\n"
                "■  REPORTS, INDICES, PLANNING and ECONOMICS")},
            {tr("AI ANALYSIS"),
             tr("Reads the portfolio as a whole, its risk, rebalancing or opportunities, or hands it "
                "to one of your agents.")},
        });
}

QWidget* DocsScreen::page_ma_analytics() {
    return make_page(
        tr("M&A ANALYTICS"), tr("Merger and acquisition analysis tools"),
        {
            {tr("OVERVIEW"), tr("Values companies and works through what a merger does to both sides. Start from a "
                                "ticker or enter your own figures; SAVE CASE keeps the work.")},
            {tr("MODULES"),
             tr("■  Valuation Toolkit — DCF, LBO, trading comparables, precedent transactions and football field\n"
                "■  Merger Analysis — accretion and dilution, synergies, pro forma, sources and uses, exchange ratio, "
                "earnout, collar\n"
                "■  Deal Database — the deals you enter, or extract from SEC filings and then verify; PRICES PAID "
                "shows premiums and multiples\n"
                "■  Startup Valuation — Berkus, scorecard, VC method, First Chicago and risk factors\n"
                "■  Valuation Range Check, Industry Metrics, Advanced Analytics and Deal Comparison")},
        });
}

// ============================================================================
// AI & Quantitative
// ============================================================================

QWidget* DocsScreen::page_ai_quant_lab() {
    return make_page(
        tr("AI QUANT LAB"), tr("Machine learning, factors and statistics for quantitative research"),
        {
            {tr("OVERVIEW"), tr("A research workbench in modules. Most take their prices from a ticker, a CSV file, "
                                "your portfolio, a watchlist or numbers you paste. Nothing here places orders.")},
            {tr("MODULES"),
             tr("■  CORE — Factor Discovery, Model Library, Backtesting, Live Signals\n"
                "■  AI/ML — Deep Agent, RL Trading, Online Learning, Meta Learning\n"
                "■  ADVANCED — High Frequency Trading, Rolling Retraining, Advanced Models, Feature Engineering, "
                "Portfolio Optimization, Factor Evaluation, Strategy Builder, Data Processors\n"
                "■  ANALYTICS — Quant Reporting, CFA Quant, GS Quant, Statsmodels, Functime, Fortitudo, GluonTS")},
            {tr("WHERE TO START"), tr("■  Statsmodels › Stationarity or Regimes: how a series behaves\n"
                                      "■  Portfolio Optimization › HRP or Min Variance: weights for your own list\n"
                                      "■  Factor Evaluation › IC Metrics: does a signal predict anything\n"
                                      "■  Test on data the model has not seen before you believe a result")},
        });
}

QWidget* DocsScreen::page_quantlib() {
    return make_page(
        tr("QUANTLIB SUITE"), tr("18 quantitative modules with 590 calculations"),
        {
            {tr("OVERVIEW"), tr("The calculations run on Fincept's servers, so you need to be signed in. Each one is "
                                "marked FREE, with its price in credits, or PRO. Ctrl+F searches all of them, and FILL "
                                "enters price, volatility and rate for a symbol.")},
            {tr("MODULES (18)"),
             tr("■  Core — conventions, distributions, basic mathematics and cash-flow legs\n"
                "■  Analysis — company ratios, DCF, credit and distress, startups, industries\n"
                "■  Curves — yield curves, forward curves, discount factors\n"
                "■  Economics — equilibrium, game theory, auctions, utility\n"
                "■  Instruments — bonds, swaps, options and futures\n"
                "■  Machine Learning — models for finance, regression included\n"
                "■  Models — short rate, Hull-White, Heston, jump diffusion, Dupire and SVI\n"
                "■  Numerical — roots, optimisation, interpolation, linear algebra, Monte Carlo integration\n"
                "■  Physics — entropy and thermodynamic measures of markets\n"
                "■  Portfolio — optimisation and efficient frontier\n"
                "■  Pricing — Black-Scholes, Black-76, Bachelier and numerical methods\n"
                "■  Regulatory — Basel III, SA-CCR, IFRS 9, liquidity, stress test\n"
                "■  Risk — VaR, stress, extreme values, CVA and XVA\n"
                "■  Scheduling — calendars and day counts\n"
                "■  Solver — bond analytics, implied rates and volatility, cash flows\n"
                "■  Statistics — distributions and time series\n"
                "■  Stochastic — Brownian motion, jumps and other processes\n"
                "■  Volatility — surfaces, SABR and local volatility")},
            {tr("RESULTS"), tr("SUMMARY, TABLE or JSON, with COPY and CSV.")},
        });
}

QWidget* DocsScreen::page_ai_chat() {
    return make_page(
        tr("AI CHAT"), tr("AI-powered financial assistant"),
        {
            {tr("OVERVIEW"), tr("Ask in your own words. The assistant can look at the terminal's screens, open them, "
                                "read tables and run the bundled analytics. Anything that moves money or deletes data "
                                "asks you first.")},
            {tr("WHICH AI ANSWERS"),
             tr("■  Fincept's own model with your account; it uses credits\n"
                "■  Your key for any of more than 30 providers, such as OpenAI, Anthropic, Gemini, DeepSeek, Mistral, "
                "Qwen, Groq, OpenRouter, Azure OpenAI or Amazon Bedrock\n"
                "■  Any other OpenAI-compatible server, or a model on your own computer with Ollama, LM Studio, vLLM "
                "or "
                "llama.cpp\n"
                "■  Set them up in Settings › LLM Config")},
            {tr("KEY FEATURES"),
             tr("■  ATTACH — files, PDFs, pictures, another screen, a portfolio or a watchlist; @ mentions one while "
                "you type\n"
                "■  / opens your saved prompts and research templates\n"
                "■  EFFORT — how long the model thinks\n"
                "■  TOOLS and NAV — may the assistant use the terminal, and may it switch screens\n"
                "■  F9 opens Chat Mode, a full-window conversation")},
            {tr("REAL-WORLD USAGE"), tr("■  Quick analysis: \"What's driving NVDA today?\"\n"
                                        "■  Strategy help: \"Write a mean reversion strategy for crypto\"\n"
                                        "■  Learning: \"Explain how VaR is calculated\"\n"
                                        "■  Data queries: \"Compare AAPL and MSFT P/E ratios over 5 years\"")},
        });
}

QWidget* DocsScreen::page_agent_config() {
    return make_page(
        tr("AGENT CONFIG"), tr("Configure and manage AI agents, teams, and workflows"),
        {
            {tr("OVERVIEW"), tr("Agent Config is the place for AI agents: those that come with the terminal, those you "
                                "build, and coding agents on your computer. It has three areas.")},
            {tr("BUILD (ALT+1)"), tr("■  AGENTS — the agents you have; about 50 come with the terminal\n"
                                     "■  CREATE — build one with its own model, instructions and tools\n"
                                     "■  TEAMS — several agents on one task\n"
                                     "■  WORKFLOWS — steps that follow each other\n"
                                     "■  PLANNER — splits a large task into steps\n"
                                     "■  TOOLS — what agents may use")},
            {tr("RUN (ALT+2)"), tr("■  RUNS and NEW RUN — start a task, follow it, and see what it cost\n"
                                   "■  CHAT — talk to an agent; AUTO-ROUTE picks the one that fits\n"
                                   "■  SCHEDULES — runs that start by themselves while the terminal is open")},
            {tr("CONNECT (ALT+3)"), tr("■  HARNESSES — Claude Code, Codex and other coding agents on this computer\n"
                                       "■  CONNECT — lets an agent you started yourself work in the terminal\n"
                                       "■  SYSTEM — the state of the agent engine")},
            {tr("AGENTS THAT COME WITH THE TERMINAL"),
             tr("Investors in the style of Warren Buffett, Benjamin Graham and others; geopolitical, economic, "
                "currency, news and supply-chain analysts; trading agents and a portfolio manager.")},
        });
}

QWidget* DocsScreen::page_alpha_arena() {
    return make_page(
        tr("ALPHA ARENA"), tr("AI models compete as traders on the same market"),
        {
            {tr("OVERVIEW"), tr("Alpha Arena lets AI models trade against each other: each gets the same crypto prices "
                                "at the same time, decides for itself, and is measured by the result. Prices are real, "
                                "trades are simulated. Live trading is not available in this version.")},
            {tr("KEY FEATURES"),
             tr("■  NEW COMPETITION — choose models, up to ten coins, starting capital, leverage and how often they "
                "decide\n"
                "■  Any provider with a key, a coding agent or a local Ollama model can take part\n"
                "■  Leaderboard — equity, return, largest fall, Sharpe ratio, open result and tokens used\n"
                "■  AGAINST HOLDING — is a model better than simply holding the coins, and is its lead more than luck\n"
                "■  MODEL CHAT, POSITIONS, TRADES, RISK and AUDIT for each model\n"
                "■  FORCE ROUND, PAUSE and KILL ALL")},
            {tr("REAL-WORLD USAGE"), tr("■  Compare how different models trade the same conditions\n"
                                        "■  Study model reasoning next to the trades it produced\n"
                                        "■  Stress-test an AI trading idea on paper before any capital is at risk")},
        });
}

// ============================================================================
// Data Sources
// ============================================================================

} // namespace fincept::screens
