// src/screens/docs/DocsScreen_Pages_Data.cpp
//
// Data-source, geopolitics, and tools/settings docs pages: DBnomics,
// Economics, Calendars, AkShare, Gov Data, Asia Markets, Trade Viz, Data
// Sources, Geopolitics, Maritime, Prediction Markets, Alt Investments,
// Relationship Map, Report Builder, Node Editor, Code Editor, Excel, Notes,
// MCP Servers, Data Mapping, File Manager, Agent Config › Runs, Settings,
// Profile.
//
// Every tab, button and number named here is one the screen really has:
// check the screen before adding a claim, and leave out what may change by
// itself (counts of datasets, endpoints, …).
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

QWidget* DocsScreen::page_dbnomics() {
    return make_page(
        tr("DBNOMICS"), tr("Economic series from central banks and statistical agencies"),
        {
            {tr("OVERVIEW"), tr("DBnomics is an open database that collects what central banks, statistical agencies "
                                "and international organisations publish: the IMF, the World Bank, the OECD, the ECB, "
                                "national offices and many more. Browse it by provider, or search all of it at once.")},
            {tr("KEY FEATURES"),
             tr("■  GLOBAL SEARCH, or step by step: PROVIDERS, DATASETS, SERIES\n"
                "■  SINGLE — chart and table of one series; ADD TO SINGLE VIEW puts several on one chart\n"
                "■  COMPARE — a grid of charts; + ADD SLOT adds a chart, and each can hold several series\n"
                "■  Chart types LINE, AREA, BAR and SCATTER; projections are marked as such\n"
                "■  IN CONTEXT — is the latest value high or low, where is it heading, has it turned\n"
                "■  TOGETHER — which of the loaded series move together, and which moves first\n"
                "■  LOAD EXAMPLE SERIES — real GDP growth of your own country\n"
                "■  EXPORT CSV")},
            {tr("REAL-WORLD USAGE"), tr("■  Macro research: GDP growth, inflation, employment data by country\n"
                                        "■  Central bank analysis: Interest rates, money supply, balance sheets\n"
                                        "■  Trade analysis: Import/export data, trade balances, tariffs\n"
                                        "■  Demographics: Population, labor force, migration data")},
        });
}

QWidget* DocsScreen::page_economics() {
    return make_page(
        tr("ECONOMICS"), tr("Macroeconomic data and analysis tools"),
        {
            {tr("OVERVIEW"), tr("Economics is a data explorer over more than 30 official and public sources. Pick a "
                                "source, then an indicator and a country; the result comes as key figures, a chart and "
                                "a table.")},
            {tr("SOURCES"),
             tr("■  By Country — official sources for 21 countries: an overview, single indicators and the yield "
                "curve. It opens on your own country\n"
                "■  International — World Bank, IMF, OECD, Eurostat, BIS, ILO, WTO, UN Comtrade, ADB, UNESCO, Our "
                "World In Data\n"
                "■  United States — FRED, Federal Reserve, BLS, BEA, US Census, Fiscal Data, EIA, CFTC, NBER Cycles\n"
                "■  Europe and other countries — ECB, ONS UK, StatCan, BCB Brazil, AkShare China\n"
                "■  Central Banks — 14 of them, among others the Bank of England, the Swiss National Bank, the "
                "Riksbank and the Reserve Bank of Australia\n"
                "■  Market Models — business cycle, equity risk premium and yield curve analytics (US data)\n"
                "■  Fincept Macro — central bank rates, sovereign CDS, credit ratings and yield forecasts; uses "
                "credits")},
            {tr("KEY FEATURES"),
             tr("■  Key figures above the data: latest value, change, year on year, minimum, maximum and average\n"
                "■  COMPARE — several countries on one indicator, when the result holds more than one\n"
                "■  IN CONTEXT and TOGETHER — is a value unusual, and which series move together\n"
                "■  Econ Calendar — this week's releases with forecast and previous value; Fincept Macro › Upcoming "
                "Macro Events looks further ahead\n"
                "■  CSV export")},
            {tr("REAL-WORLD USAGE"), tr("■  Macro trading: Position ahead of rate decisions\n"
                                        "■  Risk management: Monitor recession indicators\n"
                                        "■  FX trading: Track rate differentials for carry trades\n"
                                        "■  Asset allocation: Shift sectors based on economic cycle")},
        });
}

QWidget* DocsScreen::page_calendars() {
    return make_page(
        tr("CALENDARS"), tr("Dates of your companies, and earnings, IPO, split and economic calendars"),
        {
            {tr("OVERVIEW"), tr("Calendars shows what is coming up. The first two tabs are free; the others read the "
                                "Fincept data service, need you to be signed in and load only when you ask.")},
            {tr("TABS"),
             tr("■  My names — earnings, ex-dividend days and dividend payments of the companies you hold or watch\n"
                "■  This week — economic events of the current week by country, with their importance and forecasts\n"
                "■  Earnings, IPO, Splits and Economic calendar — any dates you choose. The cost in credits is shown "
                "before you load")},
            {tr("USAGE"), tr("■  Double-click a symbol to open it in Equity Research\n"
                             "■  SCOREBOARD sums up what the loaded calendar shows")},
        });
}

QWidget* DocsScreen::page_akshare() {
    return make_page(
        tr("AKSHARE DATA"), tr("Chinese and global market data via AkShare"),
        {
            {tr("OVERVIEW"), tr("AkShare Data is an explorer over the AkShare library: Chinese shares, funds, futures "
                                "and economic data first of all, and also bonds, currencies, energy, crypto, REITs and "
                                "world economic data.")},
            {tr("USAGE"), tr("■  Choose one of the 25 sources on the left, then an endpoint, or type in Search "
                             "endpoints\n"
                             "■  Fill in SYMBOL, START, END and PERIOD if the endpoint needs them and press EXECUTE\n"
                             "■  TABLE or JSON shows the result as it came; ANALYSIS says what the table shows as a "
                             "whole")},
            {tr("REAL-WORLD USAGE"), tr("■  China market exposure: Research A-share opportunities\n"
                                        "■  Emerging market analysis: Compare Chinese vs global markets\n"
                                        "■  Commodity trading: Track Chinese commodity demand\n"
                                        "■  Macro research: Monitor Chinese economic indicators")},
        });
}

QWidget* DocsScreen::page_gov_data() {
    return make_page(
        tr("GOVERNMENT DATA"), tr("Open-data portals of governments"),
        {
            {tr("OVERVIEW"), tr("Government Data browses the open-data portals of governments. It opens on your own "
                                "country's portal when there is one. Portals list datasets and files; ↗ OPEN opens a "
                                "file in the browser. For economic series use Economics or DBnomics.")},
            {tr("PORTALS"),
             tr("■  US Treasury — PRICES, AUCTIONS and SUMMARY of bills, notes, bonds, TIPS and floating-rate notes\n"
                "■  US Congress — BILLS and SUMMARY by Congress and type of bill\n"
                "■  Canada, Switzerland, France, Hong Kong, Australia, the United Kingdom and openAFRICA — publishers, "
                "datasets and their files\n"
                "■  CKAN Portals — eleven more in one list: Argentina, Australia, Chile, Ireland, Italy, Latvia, "
                "Mexico, the Netherlands, Slovenia, the United Kingdom and Uruguay\n"
                "■  CSV exports the list on screen")},
        });
}

// ============================================================================
// Geopolitics & Alt
// ============================================================================

QWidget* DocsScreen::page_geopolitics() {
    return make_page(
        tr("GEOPOLITICS"), tr("Conflict events, humanitarian data and trade restriction calculators"),
        {
            {tr("OVERVIEW"), tr("Geopolitics follows violent and political events around the world on a map and in a "
                                "list, adds humanitarian datasets, and works out what trade restrictions do to a "
                                "market.")},
            {tr("TABS"),
             tr("■  MONITOR — events with filters for COUNTRY, CITY and CATEGORY; BRIEFING tells what happened near "
                "shipping lanes, whether the pace is rising and what stands out\n"
                "■  HDX DATA — conflicts, humanitarian data and datasets of the Humanitarian Data Exchange\n"
                "■  RELATIONS — the most active countries and kinds of event\n"
                "■  TRADE — calculators for tariffs, quotas, trading blocs and removed barriers, on the numbers you "
                "enter")},
            {tr("WHAT COSTS CREDITS"),
             tr("Events are loaded when you press LOAD EVENTS, and live statistics when you press LOAD LIVE "
                "STATISTICS; each button shows its price in credits. BRIEFING and HDX DATA are free. The feed does not "
                "say how serious an event is, so the screen gives no risk score.")},
            {tr("REAL-WORLD USAGE"), tr("■  Risk management: Monitor geopolitical risks to your portfolio\n"
                                        "■  Commodity trading: Track supply disruptions from conflicts\n"
                                        "■  FX trading: Geopolitical risk premium in currency pricing\n"
                                        "■  ESG investing: Humanitarian impact assessment")},
        });
}

QWidget* DocsScreen::page_maritime() {
    return make_page(
        tr("MARITIME"), tr("Vessel positions, ports and shipping lanes on a map"),
        {
            {tr("OVERVIEW"), tr("Maritime shows ships on a live map, by area, by shipping lane or one by one. It gives "
                                "positions, speed and destination; it has no cargo, freight rates or waiting times.")},
            {tr("LOADING VESSELS"),
             tr("■  GLOBAL VIEW, DRAW AREA ON MAP, or one of twelve key lanes such as Hormuz, Suez, Malacca, Panama "
                "and the Taiwan Strait\n"
                "■  VESSEL SEARCH — TRACK one ship by its IMO number, with VOYAGE HISTORY\n"
                "■  Loading positions uses credits; the price is shown before you load. Ports and the marks of "
                "straits and canals are free")},
            {tr("READING THE MAP"),
             tr("■  FLEET INTELLIGENCE — how many ships are loaded, in the region and moving, and their average speed\n"
                "■  TRADE CORRIDORS — how many of the loaded ships sail between each pair of ports\n"
                "■  PORTS — the busiest container ports, a search, and the ports in the area on screen")},
        });
}

QWidget* DocsScreen::page_polymarket() {
    return make_page(
        tr("PREDICTION MARKETS"), tr("Event probabilities and trading on Polymarket and Kalshi"),
        {
            {tr("OVERVIEW"), tr("Prediction Markets follows what traders think an event is worth, and trades on it. "
                                "Choose the exchange at the top: Polymarket, Kalshi, or a demo with sample markets and "
                                "no trading.")},
            {tr("KEY FEATURES"),
             tr("■  Browse trending markets, events, sports and settled markets, with search and categories\n"
                "■  Each market has OVERVIEW, ORDER BOOK, CHART, TRADE and TRADES; Polymarket adds HOLDERS, COMMENTS "
                "and RELATED\n"
                "■  ANALYSIS — the break-even, your edge if you think the odds are different, the stake that follows "
                "from it and what stands out\n"
                "■  LEADERBOARD — the most successful traders on Polymarket")},
            {tr("TRADING"),
             tr("■  CONNECT with your Polymarket wallet key or your Kalshi API key, then use the TRADE tab\n"
                "■  These are real orders with real money; there is no paper mode here\n"
                "■  OPEN ORDERS and POSITIONS are listed below; ACCOUNT HISTORY is available for Kalshi")},
        });
}

QWidget* DocsScreen::page_alt_investments() {
    return make_page(
        tr("ALTERNATIVE INVESTMENTS"), tr("Calculators and fund books for private markets, real estate and more"),
        {
            {tr("OVERVIEW"), tr("Alternative Investments judges what has no daily price: private funds, property, "
                                "private credit, structured products. The figures are worked out on this computer from "
                                "what you enter. LIVE DATA fills in yields, futures and quotes from free sources when "
                                "you ask for it.")},
            {tr("WORKSPACES"),
             tr("■  ANALYZERS — calculators in ten asset classes, from bonds and hedge funds to annuities and digital "
                "assets\n"
                "■  PRIVATE MARKETS — your funds with IRR, TVPI, DPI, the J-curve, a comparison with public markets "
                "and the pacing of commitments\n"
                "■  REAL ESTATE — PRO FORMA for a property you enter, and REIT COMPARISON for listed ones\n"
                "■  FUND ANALYTICS — the returns of a fund or ticker against a benchmark\n"
                "■  ALLOCATION & LIQUIDITY — alternatives inside a whole portfolio, unfunded commitments and stress\n"
                "■  CREDIT & DUE DILIGENCE — loan analytics and checklists you can save")},
        });
}

// ============================================================================
// Tools
// ============================================================================

QWidget* DocsScreen::page_report_builder() {
    return make_page(
        tr("REPORT BUILDER"), tr("Financial reports with live data, templates and export"),
        {
            {tr("OVERVIEW"), tr("The Report Builder makes documents from blocks: text, tables, charts, pictures and "
                                "blocks with live data. Several screens, among others Equity Research, Derivatives and "
                                "M&A Analytics, can send what they show with Add to report.")},
            {tr("BUILDING A REPORT"),
             tr("■  Library — all your reports and more than 30 templates; Save as template keeps your own\n"
                "■  ADD BLOCK adds a block, Up and Down move it; the panel on the right edits its content, style and "
                "data source\n"
                "■  Theme, report font, Page setup with watermark, and Variables such as {{symbol}} and {{period}}\n"
                "■  AI DRAFTING — an executive summary or a title. Nothing changes until you accept it")},
            {tr("LIVE DATA"),
             tr("■  Refresh Data updates every live block; offline, blocks keep their last numbers\n"
                "■  Schedule regeneration exports the report daily, weekly or at each start, while the terminal is "
                "open")},
            {tr("EXPORT"), tr("PDF, Word, Excel (tables and chart numbers), OpenDocument, Markdown or a web page.")},
            {tr("REAL-WORLD USAGE"), tr("■  Client reports: Weekly market summary for advisory clients\n"
                                        "■  Investment memos: Structured investment thesis documents\n"
                                        "■  Risk reports: Portfolio risk metrics for compliance\n"
                                        "■  Research reports: Published equity research format")},
        });
}

QWidget* DocsScreen::page_node_editor() {
    return make_page(
        tr("NODE EDITOR"), tr("Visual workflow automation with drag-and-drop nodes"),
        {
            {tr("OVERVIEW"), tr("The Node Editor builds data, analysis and trading workflows by connecting nodes on a "
                                "canvas. A workflow runs when you start it; there is no background scheduler.")},
            {tr("KEY FEATURES"),
             tr("■  TEMPLATES — ready-made workflows to start from\n"
                "■  Nodes for market data, news and economic data, filters and calculations, alerts, orders and "
                "reports\n"
                "■  AI Agent and MCP Tool nodes\n"
                "■  Safety nodes: Risk Check, Loss Limit, Position Size Limit\n"
                "■  EXECUTE (Ctrl+Enter) runs the workflow and shows each node's result; STOP ends it\n"
                "■  IMPORT and EXPORT as JSON files")},
            {tr("PAPER AND LIVE"),
             tr("Workflows run on PAPER unless you choose LIVE in SAVE & RUN and type LIVE to confirm. A paper run "
                "never places a real order.")},
        });
}

QWidget* DocsScreen::page_code_editor() {
    return make_page(
        tr("CODE EDITOR"), tr("Fincept Notebook — Python research notebooks with a live kernel"),
        {
            {tr("OVERVIEW"), tr("The Code tab is a research notebook: code and text (markdown) cells saved as "
                                "standard .ipynb files. Each notebook has one persistent Python kernel, so the "
                                "variables a cell creates are there for the next cell, as in Jupyter. DataFrames "
                                "show as sortable tables and matplotlib charts appear inline. Opening a notebook "
                                "shows its saved outputs and never runs anything — running is always your action.")},
            {tr("START"), tr("■  With no notebook open the editor shows the start page: NEW NOTEBOOK, OPEN…, "
                             "your recent notebooks and the templates as cards (featured first)\n"
                             "■  Templates cover finance, economics, trading, portfolio and quant work; opening one "
                             "makes your own copy and runs nothing. LIVE DATA marks templates that download market "
                             "data\n"
                             "■  A notebook you had not saved when the terminal closed is offered back with RESTORE")},
            {tr("LAYOUT"), tr("■  COMMAND BAR — the notebook name (● when unsaved), NEW / OPEN / SAVE, EXPORT (save "
                              "as, a .py file or an HTML page with outputs, close), RUN, RUN ALL, STOP, RESTART, "
                              "INSERT ▾, find, and the kernel badge: Python version · environment · state (OFF, "
                              "STARTING, IDLE, BUSY, or PYTHON NOT SET UP)\n"
                              "■  RAIL (Ctrl+B) — LIBRARY: recent notebooks, templates by category and your own "
                              "notebooks, with a preview and OPEN; OUTLINE: text headings and code cells, click to "
                              "jump; VARIABLES: name, type, shape and value of everything in the kernel, "
                              "double-click to see it in the inspector\n"
                              "■  INSPECTOR (Ctrl+Shift+I) — HELP: the signature and docstring of the name under "
                              "the cursor, from the live kernel (Ctrl+I); OUTPUT: one table, figure or long text "
                              "shown large; HISTORY: every run of this session with its time, duration and outcome\n"
                              "■  STATUS BAR — kernel · environment · last run · cells · cursor · save state · "
                              "file path")},
            {tr("RUNNING CELLS"), tr("■  Ctrl+Enter runs the cell, Shift+Enter runs it and selects the next, "
                                     "Alt+Enter runs it and inserts a cell below, Ctrl+Shift+Enter runs every code "
                                     "cell top to bottom and stops at the first error\n"
                                     "■  RUN ▾ also runs all above or all below the selected cell, or restarts the "
                                     "kernel and runs all\n"
                                     "■  Output streams into the cell while it runs; the value of the last line is "
                                     "shown as in Jupyter; an error shows its traceback\n"
                                     "■  STOP (I, I) interrupts the running cell and cancels the queued ones; "
                                     "RESTART (0, 0) starts a fresh session and clears the variables; a cell that "
                                     "passes the time limit per cell (kernel menu) is stopped")},
            {tr("EDITING"), tr("■  Command mode (Esc) / edit mode (Enter), as in Jupyter: Up / Down or K / J select "
                               "a cell, A / B insert above / below, D, D deletes (Z brings it back), X / C / V cut, "
                               "copy and paste, M / Y switch text / code, O hides the output, L shows line numbers, "
                               "Alt+Up / Alt+Down move the cell, F2 renames it\n"
                               "■  Tab or Ctrl+Space completes names from the live kernel, Ctrl+/ comments lines, "
                               "Ctrl+F finds in the notebook\n"
                               "■  INSERT ▾ adds ready-made data snippets: load prices for a symbol, plot the "
                               "series, a returns & risk table, call a data connector, read a CSV — inserting runs "
                               "nothing\n"
                               "■  ⋯ ▾ → Keyboard shortcuts lists every key in the inspector")},
            {tr("ENVIRONMENTS"), tr("■  NUMPY2 — the default analytics environment (pandas, numpy 2, scipy, "
                                    "statsmodels, yfinance, …)\n"
                                    "■  NUMPY1 — vectorbt, backtesting.py, bt, ffn, PyPortfolioOpt\n"
                                    "■  Pick it from the kernel badge; the choice is saved with the notebook and "
                                    "relative file paths resolve against the notebook's folder")},
            {tr("FILES"), tr("■  NEW / OPEN / SAVE (Ctrl+N / Ctrl+O / Ctrl+S, Ctrl+Shift+S saves as); outputs "
                             "are saved in the .ipynb\n"
                             "■  Autosave (on by default, ⋯ menu) writes a saved notebook back to its file every "
                             "minute; a notebook not saved yet is kept as a recovery copy\n"
                             "■  Notebooks saved in the terminal's file storage appear in the File Manager, which "
                             "opens .ipynb files back in this tab")},
        });
}

QWidget* DocsScreen::page_excel() {
    return make_page(
        tr("EXCEL"), tr("Multi-sheet spreadsheet with an Excel-compatible formula engine"),
        {
            {tr("OVERVIEW"), tr("A workbook of sheets with formulas, imported from .xlsx, .xlsm, .csv or .tsv and "
                                "saved to .xlsx or .csv. Formulas follow Excel's rules: operator precedence, error "
                                "values (#DIV/0!, #VALUE!, #REF!, #NAME?, #N/A) that propagate instead of turning into "
                                "0, and references to other sheets (Sheet2!A1, 'My Sheet'!B2:C9).")},
            {tr("FUNCTIONS"), tr("■  Aggregates: SUM, AVERAGE, MIN, MAX, COUNT, COUNTA, MEDIAN, STDEV, VAR, LARGE, "
                                 "SMALL, PRODUCT, SUMPRODUCT, SUMIF, COUNTIF, AVERAGEIF, CORREL\n"
                                 "■  Financial: NPV, IRR, XNPV, XIRR, PMT, PV, FV, NPER, RATE\n"
                                 "■  Logic & lookup: IF, IFERROR, IFNA, AND, OR, NOT, VLOOKUP, HLOOKUP, INDEX, MATCH\n"
                                 "■  Math & text: ROUND / ROUNDUP / ROUNDDOWN, INT, MOD, ABS, SQRT, POWER, LN, LOG, "
                                 "EXP, CONCAT, LEFT, RIGHT, MID, LEN, TRIM, UPPER, LOWER, VALUE\n"
                                 "Hover the formula bar for the complete list.")},
            {tr("EDITING"), tr("■  Undo / redo (Ctrl+Z / Ctrl+Y) for edits, paste, clear and row/column changes\n"
                               "■  Copy/paste with Excel and Google Sheets: values go out as text; pasted "
                               "figures such as 1,234.50, $1,234, 12.5% or (1,200) count as numbers\n"
                               "■  Pasting inside the terminal keeps formulas and shifts relative references; "
                               "Ctrl+Shift+V pastes values only\n"
                               "■  Inserting or deleting rows and columns updates formula references\n"
                               "■  The status bar shows SUM / AVG / COUNT of the selection")},
            {tr("FILES"), tr("■  .xlsx import keeps formulas, dates, percentages and number formats; a formula "
                             "the engine cannot evaluate shows the value saved in the file (in italics)\n"
                             "■  Saving an opened workbook (Ctrl+S) changes only the cells you edited, so its "
                             "formatting, charts and comments stay; you are warned before anything would be lost\n"
                             "■  Up to 20,000 rows and 64 columns of a sheet are shown; a longer sheet says so\n"
                             "■  CSV import detects comma / semicolon / tab; CSV export writes computed values\n"
                             "■  Changes you had not saved when the terminal closed are offered back")},
        });
}

QWidget* DocsScreen::page_notes() {
    return make_page(
        tr("NOTES"), tr("Research notes and trade ideas, from the first thought to the review"),
        {
            {tr("OVERVIEW"), tr("Notes keeps your research, trade ideas and reviews. Notes are written in Markdown "
                                "with WRITE, SPLIT and READ modes, and stay on this computer between sessions.")},
            {tr("VIEWS"), tr("■  BOARD (Alt+1) — cards in lanes from idea and research to active, review and closed; "
                             "you can keep several boards\n"
                             "■  WALL (Alt+2) — every note as a card\n"
                             "■  LIST (Alt+3) — a table to sort and search")},
            {tr("KEY FEATURES"), tr("■  Type $AAPL or press + ticker to link a note to a symbol\n"
                                    "■  TEMPLATE — trade idea, earnings preparation, daily journal, post-trade review, "
                                    "or your own\n"
                                    "■  A review date shows the note as DUE until you press MARK REVIEWED\n"
                                    "■  IMPORT and EXPORT Markdown files")},
            {tr("REAL-WORLD USAGE"), tr("■  Trade journal: Record entry/exit rationale for every trade\n"
                                        "■  Research notes: Document investment theses and analysis\n"
                                        "■  Meeting notes: Record calls with management or analysts\n"
                                        "■  Watchlist notes: Add context to symbols you're tracking")},
        });
}

QWidget* DocsScreen::page_mcp_servers() {
    return make_page(
        tr("MCP SERVERS"), tr("Extra tools for the terminal's own AI"),
        {
            {tr("OVERVIEW"), tr("MCP servers are small programs that give an AI more tools. This screen adds them to "
                                "the terminal's own AI. To let Claude Code, Codex or another agent work in the "
                                "terminal, use Settings › AI Agents (MCP) instead.")},
            {tr("TABS"),
             tr("■  MARKETPLACE — servers to add with one click: Fetch, Time, Git, SQLite and PostgreSQL. ADD CUSTOM "
                "MCP SERVER takes any other: a command, its arguments and environment variables\n"
                "■  INSTALLED — start, stop, RESTART, AUTO-START and LOGS for each server\n"
                "■  TOOLS — every tool the AI can call; the terminal's own tools can be switched off here")},
            {tr("SAFETY"), tr("A server is a program that runs on your computer, and the terminal asks before it "
                              "starts one. Once it runs, the AI can call its tools without asking again: add only "
                              "servers you trust.")},
        });
}

QWidget* DocsScreen::page_data_mapping() {
    return make_page(
        tr("DATA MAPPING"), tr("Turn the rows of any source into typed fields you can export and reuse"),
        {
            {tr("OVERVIEW"), tr("Data Mapping reads rows from a source and turns them into fields with a name, a type "
                                "and a format, so that data from different places looks the same. A saved mapping can "
                                "be run again at any time.")},
            {tr("WORKFLOW"),
             tr("■  1 · SOURCE — a saved connection, a catalogue connector, a local file (CSV, TSV, JSON, NDJSON, XML, "
                "Excel, Parquet, Arrow) or an HTTP request. LOAD SOURCE fetches the first rows\n"
                "■  2 · MAPPING — choose a schema (OHLCV, QUOTE, TICK, ORDER, POSITION, PORTFOLIO, INSTRUMENT, "
                "TIMESERIES, MACRO or your own) and give each field its source column. AUTO-MATCH does most of it\n"
                "■  3 · PREVIEW — the mapped rows; cells that failed are marked with the reason\n"
                "■  RUN maps every row, keeps the output and makes it available to the rest of the terminal")},
            {tr("NOTES"), tr("■  EXPORT writes CSV, JSON or a SQLite table\n"
                             "■  Every SAVE keeps a revision; you can bring an older one back\n"
                             "■  Duplicate rows can be kept, dropped or flagged, and numbers read as 1,234.5 or "
                             "1.234,5\n"
                             "■  The key of an HTTP source is kept encrypted on this computer\n"
                             "■  A source is read only when you press LOAD SOURCE or RUN; there is no scheduler")},
        });
}

QWidget* DocsScreen::page_data_sources() {
    return make_page(
        tr("DATA SOURCES"), tr("Connectors and connections in one list"),
        {
            {tr("OVERVIEW"), tr("Data Sources lists everything the terminal can read from: catalogue connectors, which "
                                "are ready to run, and connection types for your own databases, files, cloud storage "
                                "and APIs. Filter the list by kind and category, or show only what works here.")},
            {tr("CATALOGUE CONNECTORS"),
             tr("■  Macro and central banks, government statistics, markets, crypto, energy and commodities, shipping, "
                "news, research and more; most need no key\n"
                "■  Pick a command, fill in its fields and run it. ADD KEY opens Settings › Credentials when a key is "
                "missing\n"
                "■  Results: TABLE, CHART, IN CONTEXT and PROFILE, with export and SEND TO DATA MAPPING")},
            {tr("YOUR CONNECTIONS"),
             tr("■  + NEW sets up a connection with your own credentials; TEST checks it\n"
                "■  BROWSE lists its tables or files, DATA reads rows from them\n"
                "■  Right-click a connection to edit, enable, disable or delete it\n"
                "■  Connections can be exported and imported on another computer. Secrets are included only with a "
                "passphrase")},
        });
}

QWidget* DocsScreen::page_asia_markets() {
    return make_page(
        tr("ASIA MARKETS"), tr("Chinese A and B shares, Hong Kong and US stocks through AKShare"),
        {
            {tr("OVERVIEW"), tr("The Asia Markets terminal is an explorer over the AKShare stock endpoints. Pick a "
                                "category, choose an endpoint, enter a symbol if it needs one, and press EXECUTE.")},
            {tr("CATEGORIES"), tr("REALTIME, HISTORICAL, FINANCIAL, HOLDERS, FUND FLOW, BOARDS (sectors and concepts), "
                                  "MARGIN/HSGT (Stock Connect) and HOT & NEWS")},
            {tr("USAGE"),
             tr("■  CN A, CN B, HK and US show only the endpoints of that market; the search box finds one "
                "by name\n"
                "■  Symbols are entered in the market's own format, e.g. 000001\n"
                "■  TABLE or JSON shows the result; ANALYSIS shows how broad a move is, the largest moves "
                "and what stands out\n"
                "■  Right-click a row to open the company in Equity Research and other screens")},
        });
}

QWidget* DocsScreen::page_trade_viz() {
    return make_page(
        tr("TRADE VIZ"), tr("Bilateral trade flows as a chord diagram"),
        {
            {tr("OVERVIEW"), tr("Trade Viz shows a country's annual merchandise trade with its 15 largest partners as "
                                "a chord diagram, next to a table of the partners. Values are in USD millions. Choose "
                                "among 24 countries and the years since 2010; it opens on your own country.")},
            {tr("KEY FEATURES"), tr("■  Dependence — how much of the trade hangs on the five largest partners, surplus "
                                    "and deficit, what changed and what stands out\n"
                                    "■  Order by total trade, imports, exports or balance\n"
                                    "■  Export saves the partner table as CSV")},
            {tr("DATA"),
             tr("The figures come from UN Comtrade. Countries report with a delay: when a year is not there "
                "yet, the screen offers the latest one that is.")},
        });
}

QWidget* DocsScreen::page_relationship_map() {
    return make_page(
        tr("RELATIONSHIP MAP"), tr("Who owns, runs and competes with a company"),
        {
            {tr("OVERVIEW"), tr("Search for an asset (for example AAPL, Tesla or RELIANCE) and press ANALYZE to build "
                                "a graph of the company and the entities around it.")},
            {tr("KEY FEATURES"),
             tr("■  Owners and funds, insiders, management, peers, subsidiaries, and the index and sector it moves "
                "with; for a fund also its holdings. The SHOW chips switch each kind on and off\n"
                "■  Six layouts, keys 1 to 6: tiered, hierarchy, radial, force, Sankey and matrix\n"
                "■  The width of a line can show the share held, its value, its change or the correlation\n"
                "■  Select a node for its details; TABLES shows the same data as tables and charts\n"
                "■  EXPORT saves the graph as a picture, or the data as CSV")},
            {tr("LIMITS"), tr("Subsidiaries come from SEC filings, so only companies that file in the US have them. "
                              "Customers and suppliers are not available from free sources. The status bar says which "
                              "sections could not be loaded.")},
        });
}

QWidget* DocsScreen::page_agent_workbench() {
    return make_page(
        tr("AGENT CONFIG › RUNS"), tr("Run coding agents on this computer with the terminal's tools"),
        {
            {tr("OVERVIEW"),
             tr("The RUN and CONNECT areas of Agent Config start coding agents on this machine as "
                "background tasks that use the terminal's own tools. Runs keep going when the screen is "
                "closed. Claude Code and Codex are supported; Grok Build, Cursor CLI, GitHub Copilot "
                "CLI, Gemini CLI and Qwen Code are in beta.")},
            {tr("TABS"), tr("■  RUNS — every run of every engine in one list, with costs by engine and model\n"
                            "■  NEW RUN — write a task or start from a template, and follow it live\n"
                            "■  CHAT — talk to an agent\n"
                            "■  SCHEDULES — recurring runs (e.g. a morning brief)\n"
                            "■  HARNESSES — the coding agents found on this computer: path, default model, sign-in\n"
                            "■  CONNECT — the terminal's MCP server for agents you start yourself\n"
                            "■  SYSTEM — the state of the agent engine")},
            {tr("STARTING A RUN"),
             tr("■  Install the agent's command-line program and sign in to it; HARNESSES finds it or takes its path\n"
                "■  Choose what it may do: read only, write files in its working folder, or full access (off until you "
                "allow it)\n"
                "■  Budget, time limit and number of turns can be capped for each run\n"
                "■  FOLLOW UP continues a finished run; EXPORT .MD saves its transcript\n"
                "■  Orders, spends and deletions in the terminal ask you first")},
        });
}

QWidget* DocsScreen::page_file_manager() {
    return make_page(
        tr("FILE MANAGER"), tr("Everything the terminal has saved for you, in one place"),
        {
            {tr("OVERVIEW"), tr("The File Manager lists the files the terminal tracks — exports, backtest results, "
                                "notebooks, connector configurations and files you uploaded — in one sortable "
                                "table, with a storage bar showing how much space they use (a guideline only: the "
                                "terminal never deletes your files).")},
            {tr("KEY FEATURES"), tr("■  Search by name, type or source, filter chips by the tool that created a "
                                    "file, sort by any column (newest first by default)\n"
                                    "■  The newest file is previewed when the screen opens; click any file for an "
                                    "inline preview — text and JSON as text, CSV as a table; other files offer "
                                    "the app that opens them\n"
                                    "■  UPLOAD FILES copies your own files into terminal storage; right-click → "
                                    "Save a Copy exports one back out\n"
                                    "■  Select several files for bulk delete (you are asked to confirm); F2 renames\n"
                                    "■  Open a file in the screen that understands it — a notebook in the Code "
                                    "Editor, a spreadsheet in Excel, a .fincept report in the Report Builder")},
        });
}

// ============================================================================
// Community
// ============================================================================

QWidget* DocsScreen::page_settings() {
    return make_page(
        tr("SETTINGS"), tr("Application configuration and preferences"),
        {
            {tr("LANGUAGE AND COUNTRY"),
             tr("■  Settings › General › Interface language — English and 14 other languages; the change applies at "
                "once\n"
                "■  Settings › General › Country or region — sets the exchange, currency, news, market hours and "
                "example symbols of every screen. The region list on the Dashboard changes the same setting")},
            {tr("YOUR OWN AI MODEL"),
             tr("■  Settings › LLM Config › + Add — more than 30 providers, or any other OpenAI-compatible server by "
                "its address\n"
                "■  Models on your own computer work through Ollama, LM Studio, vLLM or llama.cpp\n"
                "■  Test Connection checks the key; Save & Set Active makes AI Chat and the agents use it")},
            {tr("CONNECT CLAUDE CODE, CODEX AND OTHER AGENTS"),
             tr("■  Settings › AI Agents (MCP): press START, choose what agents may do, pick your program under "
                "CONNECT "
                "YOUR AGENT and add it\n"
                "■  Agents work the terminal as you do: open screens, read tables and charts, and run the bundled "
                "analytics. Orders, money moves, spends and deletions ask you first unless you turn on auto mode\n"
                "■  The server answers only on this computer and needs an access token")},
            {tr("SECTIONS"),
             tr("Shell:\n"
                "■  General — Window behaviour, country and language\n"
                "■  Appearance — Theme, fonts, density, ticker and chat bubble\n"
                "■  Currency & Number Format — Reporting currency, separators and decimals\n"
                "■  Notifications — Alert channels (Telegram, Discord, Slack, email, …)\n"
                "■  Keybindings — Change the keys of the terminal's commands\n"
                "■  Voice — Speech-to-text and text-to-speech\n"
                "■  Logging and Developer — Log levels, DataHub inspector, experimental options\n\n"
                "Profile:\n"
                "■  Profiles — Separate profiles with isolated data\n"
                "■  Credentials — API keys for data providers and exchanges\n"
                "■  Security — PIN, auto-lock and audit log\n"
                "■  Data Sources — Connectors, substitute price sources and the internet proxy\n"
                "■  LLM Config — AI providers, profiles and the terminal's own AI\n"
                "■  AI Agents (MCP) and MCP Servers — Outside agents, and extra tools for the terminal's AI\n"
                "■  Python Env — Analytics runtime and packages\n"
                "■  Storage & Cache — Disk usage, cleanup and daily backups with restore\n"
                "■  Cloud Sync — Backup and sync")},
        });
}

QWidget* DocsScreen::page_profile() {
    return make_page(
        tr("PROFILE"), tr("User account, subscription, and usage tracking"),
        {
            {tr("OVERVIEW"), tr("The Profile screen displays your account information, subscription status, "
                                "usage statistics, and billing history.")},
            {tr("KEY FEATURES"), tr("■  Overview — Account details, edit profile, credit balance and plan\n"
                                    "■  Usage — 30-day summary, daily usage, your most-used endpoints and how long the "
                                    "credits last\n"
                                    "■  Security — API key (show / copy / regenerate), two-factor sign-in with a code "
                                    "by e-mail, verification status, login history\n"
                                    "■  Billing — Current plan, credit balance and payment history, with UPGRADE "
                                    "TO PRO (free accounts) or MANAGE PLAN (paid) opening Plans & Pricing\n"
                                    "■  Support — Contact details; open tickets from the Support screen\n"
                                    "■  Logout and delete account")},
            {tr("REAL-WORLD USAGE"), tr("■  Monitor your plan and credit balance\n"
                                        "■  Move from Free to Pro ($10/month) when you need more credits\n"
                                        "■  Track API usage to stay within limits\n"
                                        "■  Review past payments in the payment history table")},
        });
}

// ============================================================================
// Sidebar
// ============================================================================

} // namespace fincept::screens
