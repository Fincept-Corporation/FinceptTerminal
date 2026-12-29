#include "core/i18n/CatalogTexts.h"

#include <QCoreApplication>

namespace fincept::i18n {

namespace {
// The texts of resources/component_catalog.json and resources/data_connectors.json, for lupdate only: it does
// not read JSON. A text missing here still shows, in English. Nothing reads this list at run time.
[[maybe_unused]] const char* const kCatalogTextList[] = {
    QT_TRANSLATE_NOOP("CatalogTexts", "Core"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Dashboard"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Customizable widget grid — quotes, charts, news, notes"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Markets"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Cross-asset market overview and movers"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Watchlist"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Symbol lists with live quotes"),
    QT_TRANSLATE_NOOP("CatalogTexts", "News"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Global news wire with category filters and sentiment"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Crypto"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Crypto Center"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Connect your Solana wallet, view $FNCPT + SOL balances"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Trading"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Crypto Trading"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Order entry + real-time book for Kraken / HyperLiquid"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Equity Trading"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Multi-account equity trading across 16+ brokers"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Trade Journal"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Your trades with their costs, notes and statistics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Algo Trading"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Strategy runner, order router, and execution analytics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Backtesting"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Historical strategy simulation and reporting"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Trade Viz"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Order and position visualisation on price charts"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Research"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Portfolio"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Holdings, P&L, allocation and performance attribution"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Equity Research"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fundamentals, technicals, peers, sentiment in one view"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Screener"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Filter and rank stocks by fundamentals and technicals"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Calendars"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Earnings, IPO, split and economic event calendars"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Derivatives"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Bond, option, swap and CDS pricing"),
    QT_TRANSLATE_NOOP("CatalogTexts", "F&O"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Option chain, strategy builder, OI analytics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Surface Analytics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Volatility surfaces, Greeks, yield curves, correlation"),
    QT_TRANSLATE_NOOP("CatalogTexts", "M&A Analytics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Deal comparables, accretion/dilution, event studies"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Alt. Investments"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Private markets, real assets, infrastructure screens"),
    QT_TRANSLATE_NOOP("CatalogTexts", "QuantLib"),
    QT_TRANSLATE_NOOP("CatalogTexts", "QuantLib Suite"),
    QT_TRANSLATE_NOOP("CatalogTexts", "18 quantitative analysis tools — curves, models, risk"),
    QT_TRANSLATE_NOOP("CatalogTexts", "AI Quant Lab"),
    QT_TRANSLATE_NOOP("CatalogTexts", "ML factor discovery, HFT, RL trading, vision quant"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Alpha Arena"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Competitive strategy arena with leaderboards"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Agent Config"),
    QT_TRANSLATE_NOOP("CatalogTexts", "LLM agent framework configuration (hedge fund, macro)"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Agent Workbench"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Claude Code / Codex agents on live terminal data, schedules"),
    QT_TRANSLATE_NOOP("CatalogTexts", "MCP Servers"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Model Context Protocol server management"),
    QT_TRANSLATE_NOOP("CatalogTexts", "AI Chat"),
    QT_TRANSLATE_NOOP("CatalogTexts", "In-terminal chat with market-aware tool-use"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Economics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Macro dashboards — FRED, IMF, World Bank, OECD"),
    QT_TRANSLATE_NOOP("CatalogTexts", "DBnomics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "80+ provider unified economic data browser"),
    QT_TRANSLATE_NOOP("CatalogTexts", "AkShare Data"),
    QT_TRANSLATE_NOOP("CatalogTexts", "China markets and alternative data"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Asia Markets"),
    QT_TRANSLATE_NOOP("CatalogTexts", "APAC market overview — JP, KR, IN, CN, SG, HK"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Geopolitics"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Relationship maps, conflicts, sanctions monitors"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Government Data"),
    QT_TRANSLATE_NOOP("CatalogTexts", "US/EU/UK government open-data feeds"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Maritime"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Vessel tracking, port activity, shipping flows"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Prediction Markets"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Polymarket and Kalshi event odds + order book"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Relationship Map"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Entity relationship graph explorer"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Tools"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Node Editor"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Visual workflow node editor with 12 node categories"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Code Editor"),
    QT_TRANSLATE_NOOP("CatalogTexts", "In-app code cells — Python, SQL, shell"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Excel"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Spreadsheet grid with formulas, XLSX import/export"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Report Builder"),
    QT_TRANSLATE_NOOP("CatalogTexts", "PDF/HTML reports from terminal data"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Data Sources"),
    QT_TRANSLATE_NOOP("CatalogTexts", "100+ connectors — APIs, DBs, websockets"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Data Mapping"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Transform and route between data sources"),
    QT_TRANSLATE_NOOP("CatalogTexts", "File Manager"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Project-local file browser"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Notes"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Markdown scratchpad with live preview"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Community"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Profile"),
    QT_TRANSLATE_NOOP("CatalogTexts", "User profile and account"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Settings"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Preferences, keybindings, themes, voice, LLM"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Support"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Ticket + support"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Docs"),
    QT_TRANSLATE_NOOP("CatalogTexts", "In-app documentation"),
    QT_TRANSLATE_NOOP("CatalogTexts", "About"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Version, license, credits"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Macro & Central Banks"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Brazil"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the BCB SGS (Sistema Gerenciador de Series Temporais) API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Malaysia"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the BNM Open API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Canada"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the Bank of Canada Valet API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "United Kingdom"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bank of England Statistical Interactive Database: Bank Rate, SONIA, sterling exchange rates, "
                      "quoted and effective interest rates, monetary aggregates and gilt yields."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Israel"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the Bank of Israel public APIs."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Japan"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bank of Japan Time-Series Data Search: any BoJ series by code (FX, rates, money, prices) as a "
                      "dated table."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Global"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bank for International Settlements: central bank policy rates, effective and US dollar exchange "
                      "rates, total credit, credit gaps, debt service ratios, residential property prices, consumer "
                      "prices and the full SDMX structure catalogue."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Global credit, debt securities, banking stats, effective exchange rates, property prices. No API "
        "key required."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Central & Eastern Europe"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Official exchange-rate tables from the central banks of Poland (incl. gold), Croatia, the Czech "
                      "Republic, Hungary and Israel."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Turkey"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches exchange rate data from the TCMB public XML bulletin service."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Croatia"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches exchange rate data from the HNB public REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Czech Republic"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the CNB public REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Euro Area"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Official ECB exchange rates, monetary stats, bond yields, balance of payments. No API key "
                      "required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "EconDB: global economic indicators by country, country profiles and main macro series."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Economic calendar of the current week from Forex Factory's public export: release time, currency, "
        "impact, forecast and previous value per event (no actuals)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "ECB statistical data: euro reference exchange rates and euro-area AAA / all-ratings yield curves "
        "(spot, instantaneous forward, par)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "United States"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Federal Reserve data: fed funds, SOFR and overnight bank funding rates, Treasury rates and yield "
        "curve, money measures and SOMA holdings."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Federal Reserve Economic Data: 800k+ US and international series — observations, search, "
                      "categories and releases."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Broader macro coverage from FRED — yield curves, money supply, credit conditions, financial "
                      "stress, consumer sentiment, PCE inflation, and more."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "IMD World Competitiveness Yearbook + WEF GCI proxy via World Bank: competitiveness indicators by "
        "country."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Government, corporate, and household debt ratios globally via the IMF Data Mapper API (covers "
                      "fiscal monitor, WEO, and global debt database indicators)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Banking system depth, efficiency, stability, and access indicators for 200+ countries via the "
                      "World Bank Global Financial Development database."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "IMF World Economic Outlook series and projections (DataMapper), international reserves (IRFCL), "
                      "direction of trade (IMTS) and any IMF SDMX dataflow."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "IMF DataMapper API: WEO forecasts, global debt, fiscal monitor, and financial soundness "
                      "indicators for 190+ countries."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Latin America & Caribbean"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "IDB lending operations in Latin America and the Caribbean - projects, approvals by "
                      "country/sector/year, sectors and countries - from the IDB Open Data portal's projects dataset "
                      "(CKAN datastore API, no key)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Long-term US market valuation and macro history (no key): Shiller CAPE, S&P 500 P/E and price "
                      "levels (multpl.com tables) and a Buffett indicator, Fed funds rate, GDP and CPI from FRED's "
                      "public CSV download."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches long-run GDP per capita estimates for 169 countries back to year 1 from the Maddison "
                      "Project Database, as published by Our World in Data (MPD 2023, to 2022)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "S&P 500 valuation history from multpl.com: Shiller CAPE, P/E, dividend and earnings yield, "
                      "price/sales and 40+ other series."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Hungary"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches exchange rate data from the MNB SOAP web service."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Poland"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the NBP Public Web API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Romania"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the BNR public XML API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Fetches NBER (National Bureau of Economic Research) business cycle dates, macroeconomic datasets, "
        "and public-use datasets."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Norway"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the Norges Bank open data SDMX API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "OECD SDMX API: real GDP, CPI, unemployment, GDP forecasts, interest rates and trade balance by "
                      "country, plus an economic summary."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Fetches national accounts, productivity, and living standards data from the Penn World Table for "
        "185 countries from 1950 (no key required). Read from the official workbook on DataverseNL; the "
        "edition and the definitions of the variables come from the workbook itself."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Australia"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches statistical data from RBA published CSV tables."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Sweden"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the Riksbank SWEA REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Switzerland"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Fetches data from the SNB Data Portal REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches sovereign credit ratings and government bond yields from the Trading Economics API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "United Nations Conference on Trade and Development: world trade, FDI flows, maritime transport, "
                      "investment policy, and development data."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "UNCTADstat's data API needs per-user ClientId/ClientSecret credentials "
        "(unctadstat-user-api.unctad.org answers HTTP 401) and its keyless bulk files are 7z archives; the "
        "connector implements neither yet (checked 2026-10-13)"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Human Development Index (HDI), Gender Inequality Index (GII), and Multidimensional Poverty Index "
        "(MPI) for all countries via the UNDP HDR API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "World Bank extended indicators: climate, poverty, gender, education, health, and governance data "
        "beyond basic coverage."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Fetches financial inclusion data — bank accounts, digital payments, credit access, savings rates, "
        "and mobile money for 140+ countries from the Global Findex database."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "World Bank Open Data (WDI): countries, indicators, GDP per capita, commodity prices, economic "
                      "snapshots and regional comparisons."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Sovereign debt, fiscal balance, tax revenue, expenditure, debt service and external debt from the "
        "World Bank Open Finances / WDI APIs (no key needed). Not affiliated with Fitch."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Government & Statistics"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "ABS Data API (SDMX, keyless): Australian GDP, CPI, labour force, merchandise exports, population "
        "and any of the ~1,200 ABS dataflows."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bureau of Economic Analysis: NIPA and regional accounts, GDP by industry, international "
                      "transactions and investment, input-output tables."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Without a key BEA answers with empty results."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US labor statistics: CPI, employment, wages, productivity and employment-cost series and "
                      "overviews."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US Census International Data: population, demographics, economic development indicators for all "
                      "countries (IDB). Estimates for past years, the bureau's projections for future ones (to 2100)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "National CKAN open-data portals (Argentina, Australia, Chile, Ireland, Italy, Latvia, Mexico, "
        "Netherlands, Slovenia, United Kingdom, Uruguay): publishers, datasets, keyword search, resources "
        "and dataset details."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Congress.gov: bills by congress and type, bill details, full text, summaries and related data."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "data.gov.au (CKAN): Australian government organizations, datasets, resources and keyword search."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "data.gov.uk (CKAN): publishers, datasets, resources, previews and keyword search."),
    QT_TRANSLATE_NOOP("CatalogTexts", "European Union"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "GDP, employment, trade, prices, population for all EU/EEA countries. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Eurostat additional datasets: energy balance, industrial production, retail trade, construction "
                      "output, trade in goods, and tourism statistics."),
    QT_TRANSLATE_NOOP("CatalogTexts", "France"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "French public APIs: data.gouv.fr datasets and tabular resources, API Géo (municipalities, "
                      "departments, regions) and, with an API Entreprise key, company lookups by SIREN/SIRET."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Only the company command needs ENTREPRISE_API_KEY."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Germany"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "GovData.de (CKAN): German federal and state publishers, datasets, resources, previews and keyword "
        "search."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "GovInfo (US GPO): collections, packages, Congressional Record, Federal Register, court opinions, "
        "public laws and GAO reports."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Falls back to the rate-limited DEMO_KEY."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "GovTrack US Congress: bill tracking, voting records, committee data, member statistics."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "www.govtrack.us, including /api/v2, answers every non-browser request with a Cloudflare "
        "JavaScript challenge (HTTP 403 'Just a moment...', cf-mitigated: challenge) that a script cannot "
        "pass, and the API has no key to authenticate with - use congress_gov_data.py for bills, votes and "
        "members (checked 2026-11-16)"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "HUD: Fair Market Rents, income limits and housing problems (CHAS) from the HUD User API (free "
                      "token), public housing and opportunity zones from HUD's open map layers (no token)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Rents, income limits and housing problems (fmr, fmr_history, income_limits, chas) need a free HUD "
        "token; public_housing and opportunity_zones work without one."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "ILOSTAT (ILO): unemployment, employment, wages, hours of work, informality and social protection "
        "statistics."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "US individual income tax statistics from the files of the IRS Statistics of Income (SOI) program: "
        "returns, income and tax by state and income class, and the shares of the top earners."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Official Development Assistance (ODA) flows, multilateral aid, aid by sector, ODA/GNI and "
                      "donor/recipient lists from the OECD Development Assistance Committee (DAC) tables, via the "
                      "keyless OECD SDMX API (sdmx.oecd.org; the old stats.oecd.org SDMX-JSON service was retired)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Provides health expenditure, life expectancy, disease burden, pharmaceutical market data, health "
        "workforce, and hospital statistics for OECD countries. Source: OECD Data Explorer SDMX API "
        "(sdmx.oecd.org, agency OECD.ELS.HD), no key needed."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "UK Office for National Statistics (ONS): UK GDP, CPI, labour market, trade, earnings, debt, house "
        "prices."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Open Government Canada (CKAN): federal publishers, datasets, resources, previews and keyword "
                      "search."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Open Parliament / They Vote For You: parliamentary votes, member records for multiple countries "
                      "(TheyWorkForYou API)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Africa"),
    QT_TRANSLATE_NOOP("CatalogTexts", "openAFRICA: African open-data portal (CKAN) organizations and datasets."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "opendata.swiss (CKAN): Swiss publishers, datasets, resources, previews and keyword search."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "OpenSecrets: US campaign finance, lobbying data, PAC contributions, revolving door. OpenSecrets "
                      "closed this API in April 2025 and gives out no new keys."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "OpenSecrets closed its API in April 2025 and gives out no new keys. Campaign finance data is free "
        "from the FEC (https://api.open.fec.gov/developers/), lobbying data from the US Senate "
        "(https://lda.gov/api/)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Our World in Data grapher charts (CO2, energy, life expectancy, poverty, GDP per capita, "
                      "democracy) by country and year, plus indicator search and lookup."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Spain"),
    QT_TRANSLATE_NOOP("CatalogTexts", "datos.gob.es: Spanish government catalogues, datasets and resources."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Statistics Canada: Canadian economic, social, demographic data — GDP, trade, labour, housing."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Finland"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Statistics Finland PxWeb API: browse the table tree (nodes), read table metadata and query table "
        "data."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Statistics Sweden PxWeb API: category tree, table metadata, population, GDP, employment and CPI."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "TreasuryDirect: Treasury security prices and auction results (prices are published end-of-day on "
        "business days)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "UN Comtrade: bilateral trade flows by reporter, partner, commodity and period; country "
                      "import/export profiles and sector trade."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Without UN_COMTRADE_API_KEY calls are limited to 500 records (preview endpoints)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Detailed bilateral trade flows by HS chapter, trade balances, and services trade via the UN "
                      "Comtrade public preview API (500 records per call, no key required)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "UN World Population Prospects: population projections, demographic indicators for all countries "
                      "1950-2100."),
    QT_TRANSLATE_NOOP("CatalogTexts", "All 17 SDG goals, 230+ indicators for all countries. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches national accounts, environment accounts, demographic statistics, and gender statistics "
                      "for all countries from the UN Statistics Division SDG and SNA APIs."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "UNESCO Institute for Statistics: education, science and culture indicators by country and region."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Provides refugee populations, displacement figures, asylum applications, demographic breakdowns, "
        "stateless persons, and returns data from UNHCR."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Child mortality, immunization, nutrition, education and water/sanitation indicators for all "
                      "countries via the keyless UNICEF SDMX API (UNICEF Data Warehouse, GLOBAL_DATAFLOW)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US Census Bureau API: ACS demographics, trade statistics, economic census, and population "
                      "estimates."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US Treasury fiscal data: debt to the penny, interest rates, exchange rates, and account "
                      "statements via the FiscalData Treasury API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US Treasury FiscalData: debt to the penny, average interest rates, interest expense, exchange "
                      "rates and record debt."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides mortality, disease burden, health systems, nutrition, and immunization data for 200+ "
                      "countries via the WHO GHO OData API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Vaccination coverage (WHO/UNICEF WUENIC estimates) and reported cases of vaccine-preventable "
                      "diseases, by country, WHO region or globally, from the keyless WHO Global Health Observatory "
                      "OData API (ghoapi.azureedge.net)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides life expectancy, literacy, Gini coefficient, HDI-related indicators, and poverty "
                      "headcount data for countries worldwide."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "World Bank WITS: trade statistics, tariffs and non-tariff measures by reporter, partner, product "
        "and year."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Worldometers real-time statistics: world population counter, COVID stats, countries data via "
                      "disease.sh API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "WTO APIs: quantitative restrictions, ePing SPS/TBT notifications, trade timeseries indicators and "
        "trade-facilitation data."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "The WTO data APIs need WTO_API_KEY; available_apis and overview work without it."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Markets & Equities"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Alpha Vantage real-time and delayed stock quotes."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Forex, crypto, commodities, economic indicators, sector performance."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Cboe delayed quotes and history for equities and indices, index constituents and snapshots, "
                      "symbol / index search and option chains with greeks from Cboe's public CDN."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "CBOE VIX historical data and CBOE indices: VIX, VIX3M, VVIX, SKEW directly from the CBOE CDN CSV "
        "endpoint. Parses CSV and converts to JSON."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "CFTC Commitments of Traders: COT positions by market, market sentiment, position summaries and "
                      "historical trends."),
    QT_TRANSLATE_NOOP("CatalogTexts", "An app token only raises Socrata rate limits."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "End-of-day historical data for 70+ exchanges, fundamental data, bulk downloads."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "200+ currencies, no key, no rate limit. Uses open.er-api.com and fawazahmed0 CDN as fallback."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "US bank financial health, assets, capital ratios, NPL, and data for all FDIC-insured banks via "
                      "the FDIC BankFind Suite API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "DCF valuations, analyst estimates, insider trading, institutional holdings — extended free tier."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Financial Modeling Prep: quotes, profiles, price history, financial statements and ratios, ETFs, "
        "crypto, news, economic calendar, insider and institutional ownership."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Real-time quotes, fundamentals, earnings calendar, SEC filings, sentiment, forex, and crypto data "
        "via the Finnhub Stock API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "ECB reference exchange rates, 30+ currencies, daily history back to 1999. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches Legal Entity Identifier (LEI) data including global company identification, ownership "
                      "structures, and parent-child relationships from the GLEIF API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Financial data, news sentiment, economic indicators — free tier."),
    QT_TRANSLATE_NOOP("CatalogTexts", "End-of-day data for 70+ global exchanges, tickers, splits, dividends."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Nasdaq public data: equity search and screener, dividend / earnings / IPO / economic calendars "
                      "and market overview."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Only top_retail (Nasdaq Data Link RTAT) needs NASDAQ_API_KEY."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Financial, economic, and alternative datasets — Fed data, commodities, futures."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Nasdaq Data Link answers HTTP 403 without a key."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches adjusted end-of-day US stock prices, dividends, and splits for 3000+ stocks via the "
                      "Nasdaq Data Link (formerly Quandl) WIKI dataset."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Open Exchange Rates free tier: 170+ currency rates, historical rates, time-series, and OHLC data."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "OpenBB Platform public endpoints: stocks, macro, alternatives, ETF holdings, economic calendar."),
    QT_TRANSLATE_NOOP("CatalogTexts", "The OpenBB Hub API answers HTTP 401 without a token."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches global corporate registry data — company information, officers, and filings for 200M+ "
                      "companies worldwide. Requires a free API key for full access."),
    QT_TRANSLATE_NOOP("CatalogTexts", "OpenCorporates answers HTTP 401 without an API token."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Map tickers/ISINs/CUSIPs to global FIGI identifiers. 1700+ asset classes globally. No key for "
                      "basic use (higher rate with OPENFIGI_API_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "A key only raises rate limits."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "US stocks OHLCV, trades, quotes, market-wide aggregates, options, crypto, and forex data via the "
        "Polygon.io REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Congress trades, government contracts, insider transactions, lobbying — free tier."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Redfin Data Center: US housing market metrics — median sale price, days on market, sale-to-list "
        "ratio, new listings by metro via public S3 bucket. Files: "
        "redfin-public-data.s3.us-west-2.amazonaws.com/redfin_data_center/housing_market/ (plain CSV, "
        "newest period first; the old redfin_market_tracker/*.tsv000.gz files were withdrawn - S3 answers "
        "HTTP 403)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "SEC EDGAR: company filings, CIK/symbol mapping, filing content, insider and institutional "
                      "ownership, company facts and XBRL financial statements."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "SEC EDGAR XBRL Company Facts: structured financial data — revenue, EPS, balance sheet for all "
                      "public US companies (no API key required)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Free fundamental financial data — income statements, balance sheets, cash flows for 4000+ US "
                      "companies."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "EOD stock prices, intraday IEX data, crypto prices, forex, news — generous free tier."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Screener data, economic calendar, market overview using public endpoints."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Global stocks, forex, crypto, ETFs OHLCV — 800+ exchanges, 70+ countries."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "time_series, quote, price and the other per-symbol endpoints need TWELVE_DATA_API_KEY; the "
                      "exchange, cryptocurrency and forex-pair lists are keyless."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Market summary, trending, movers, options chain via public Yahoo JSON APIs."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Yahoo Finance via yfinance: quotes, price history, company info, financial statements and ratios, "
        "news and symbol search."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Zillow Research: median home values, rents, inventory, price cuts by zip/metro/state via direct "
                      "CSV download and parse from Zillow static files."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Crypto & DeFi"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Alternative.me: Fear & Greed Index, crypto fear gauge, global market sentiment (no API key "
                      "required)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bitcoin network stats, hashrate, mempool, tx volumes, address data. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "1000+ crypto prices, market caps, volumes, exchange data, candles. Requires a free CoinCap API "
                      "key (COINCAP_API_KEY) - the keyless v2 API (api.coincap.io) was retired."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "CoinGecko: coin prices, markets, history, trending coins, exchanges, NFTs and public-company "
                      "treasuries."),
    QT_TRANSLATE_NOOP("CatalogTexts", "A Pro key switches to the Pro API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Crypto futures open interest, funding rates, liquidations, long/short ratios across 30+ exchanges."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "CoinMarketCap Basic tier: top crypto listings, prices, market caps, categories, and global "
                      "metrics via the CoinMarketCap Pro API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "71000+ assets, market caps, OHLCV, exchanges, events. No API key required for public endpoints."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "OHLCV historical for 5700+ coins, social stats, news, exchange volume. Requires a free CoinDesk "
                      "Data / CryptoCompare API key (CRYPTOCOMPARE_API_KEY): since the move to CoinDesk Data, "
                      "min-api.cryptocompare.com answers every keyless call with HTTP 401 \"API key required\"."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "min-api.cryptocompare.com (now CoinDesk Data) answers every keyless call with HTTP 401 'API key "
                      "required'."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "TVL for 3000+ DeFi protocols, chain TVL, yield pools, bridges, fees. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts", "DEX pair prices, volume, liquidity across 80+ chains. No API key required."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Bitcoin/Ethereum on-chain metrics — active addresses, tx count, hash rate, NVT ratio."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Crypto asset directory (sector, category, tags, rank) and the metrics catalogue keyless; asset "
                      "details, market data, time series and news with a Messari API key (MESSARI_API_KEY)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Messari answers every keyless request with HTTP 402 (checked 2026-11-17): the asset list, metrics "
        "catalogue and news need MESSARI_API_KEY too."),
    QT_TRANSLATE_NOOP("CatalogTexts", "China & Asia"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Asia-Pacific"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Asian Development Bank Key Indicators Database (KIDB): population, GDP, financial and trade "
                      "indicators for Asia-Pacific economies."),
    QT_TRANSLATE_NOOP("CatalogTexts", "China"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "BaoStock: China A-share daily bars, fundamentals (profit, growth, balance sheet, cash flow, "
                      "DuPont), index constituents and macro rates."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Hong Kong"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Hong Kong government data portal: categories, datasets, resources and historical files."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Singapore"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides access to Singapore's open data portal including real-time APIs and catalog APIs."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "e-Stat: Japanese official statistics — table catalogue, metadata, classifications and data by "
                      "area and period."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Energy, Commodities & Climate"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "GHG emissions for 350M+ assets globally, country/sector level, from 2015, in tonnes. No API key "
                      "required (Climate TRACE API v6)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "National climate pledges (NDCs), GHG emissions inventories, sectoral targets, and adaptation data "
        "via the Climate Watch API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "The dataset catalogue of the Climate Data Store, and the global 2 m air temperature (ERA5, daily) "
        "of ECMWF's Climate Pulse with its anomaly against 1991-2020. No key needed."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides access to Weekly Petroleum Status Report and Short Term Energy Outlook data."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Short-Term Energy Outlook tables need EIA_API_KEY."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "EIA Electricity: US generation by source, capacity, grid demand, retail prices by state."),
    QT_TRANSLATE_NOOP("CatalogTexts", "The EIA v2 API answers HTTP 403 without a key."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "EIA Natural Gas: Henry Hub prices, storage levels, production, consumption, LNG exports."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "EIA Petroleum data: crude oil inventory, imports/exports, refinery runs, gasoline prices by "
                      "region."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Monthly energy history and forecasts: oil, natural gas, electricity and coal via EIA API v2 (free "
        "key required via EIA_API_KEY). Each row says whether it is a forecast."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides yearly/monthly electricity generation, demand, CO2 emissions, and carbon intensity for "
                      "200+ countries. Data licensed under CC BY 4.0."),
    QT_TRANSLATE_NOOP("CatalogTexts", "The Ember API answers HTTP 403 without a key."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Renewable power capacity (IRENA), total energy supply by source and CO2 intensity (IEA) from the "
        "agencies' open statistics APIs - no API key needed."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Europe"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "ENTSO-E (European electricity grid): power generation, load, cross-border flows, capacity, prices."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "The security token is free: register on the Transparency Platform, then request API access from "
                      "the ENTSO-E helpdesk."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "ENTSO-G (European gas grid, keyless): daily physical gas flows - storage withdrawal and "
                      "injection, LNG terminals, production, deliveries, and flows between countries point by point. "
                      "Quantities in GWh per day."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Wrapper for the UN Food and Agriculture Organization (FAO) FAOSTAT database. Covers crop "
                      "production, trade, food security, emissions, prices, land use, and more."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "FAOSTAT's keyless API host fenixservices.fao.org is offline (Cloudflare 521) and its replacement "
        "faostatservices.fao.org/api/v1 answers HTTP 401 'Missing Authorization Header' (the website "
        "obtains a token through a browser-only guest handshake); only list_domains / list_datasets, which "
        "read the keyless bulk catalogue at bulks-faostat.fao.org, still work (checked 2026-11-16)"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Country-level tree cover loss and its emissions, integrated deforestation alerts, forest carbon "
        "stocks/flux, protected areas and VIIRS fire alerts via the Global Forest Watch Data API (free API "
        "key: GFW_API_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Global Solar Atlas (World Bank/Solargis): long-term solar irradiance (GHI, DNI, DIF), "
                      "optimal-tilt irradiance, PV output potential and air temperature for any location worldwide "
                      "(keyless)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "IEA world energy statistics (free tier): total energy supply by source, final consumption, "
        "electricity generation by fuel and CO2 emissions by sector, for 150+ countries (no key). Uses the "
        "keyless JSON endpoints behind the IEA Energy Statistics Data Browser "
        "(api.iea.org/stats/indicator); they are not a documented API and may change."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "IRENASTAT (keyless PxWeb API): installed electricity capacity (MW) and generation (GWh) by "
                      "country/region and technology, renewable share of capacity/generation, and public investment in "
                      "energy by technology."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Gold, silver, platinum, palladium, and copper real-time and historical prices via the Metals.dev "
        "API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides weather observations, climate normals, storm events, and sea level data from NOAA's "
                      "Climate Data Online REST API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Global weather forecasts + 80yr historical for any lat/lon, free, no API key."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Air quality data from 30,000+ stations in 100+ countries — PM2.5, PM10, NO2, CO, SO2, O3 via "
                      "OpenAQ API v3 (free key required via OPENAQ_API_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "OpenAQ v3 answers HTTP 401 without a key."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "CO2 emissions, energy mix, per-capita emissions for all countries via OWID GitHub raw CSV (no key "
        "required). CO2 columns are in million tonnes, per-capita columns in tonnes per person."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "USDA Economic Research Service ARMS (Agricultural Resource Management Survey) API: farm income "
                      "statements, balance sheets and financial ratios by year, state and farm type (api.data.gov key: "
                      "USDA_ERS_API_KEY)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Production, Supply and Distribution (PSD) balance sheets - area, yield, production, trade, "
        "consumption and stocks - by commodity and country, plus world totals, from the USDA FAS OpenData "
        "API (api.data.gov key: USDA_FAS_API_KEY; falls back to the rate-limited public DEMO_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Without a key the shared api.data.gov DEMO_KEY is used (about 10 requests/hour per IP); a free "
                      "api.data.gov key lifts the limit."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "US agricultural production, prices, acreage, and livestock data for all commodities via the USDA "
        "National Agricultural Statistics Service Quick Stats API."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "AQI for 11000+ stations globally, PM2.5/PM10/NO2/CO/SO2/O3. Requires free API key via WAQI_TOKEN "
        "env var."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Without a token the shared 'demo' token only covers a few stations."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "CMIP6 temperature/precipitation projections, climate-hazard indicators and ERA5 history by "
                      "country via the World Bank Climate Change Knowledge Portal API (cckpapi, no key required)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "World Bank Pink Sheet: 70+ commodity prices and price indices, monthly from 1960 (no key "
                      "required). Read from the official CMO-Historical-Data-Monthly.xlsx workbook (the Pink Sheet is "
                      "not served by the World Bank indicators API)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Shipping"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Live AIS vessel positions and ship static data (name, type, destination, ETA) from the "
                      "AISStream.io WebSocket feed, collected for a few seconds into a snapshot (free key: "
                      "AISSTREAM_API_KEY)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Provides vessel tracking, fishing activity hours, port events, and AIS data for vessels worldwide "
        "via the Global Fishing Watch public API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "MarineTraffic free tier: vessel positions, expected arrivals, port congestion data via "
                      "MarineTraffic API (free key required)."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Geospatial & Geopolitics"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides political violence events, protest data, conflict fatalities, actor information, and "
                      "trend analysis for countries globally. Needs a free myACLED account (ACLED_EMAIL + "
                      "ACLED_PASSWORD; ACLED no longer issues API keys)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "ACLED retired API keys in 2025: the connector signs in with a free myACLED account (ACLED_EMAIL + "
        "ACLED_PASSWORD) via OAuth."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Global Trade Alert: protectionist and liberalizing trade-policy interventions worldwide (GTA API; "
        "jurisdiction and intervention-type lists are keyless, intervention data needs a GTA API key: "
        "GTA_API_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Jurisdiction and intervention-type lists are keyless; intervention data needs a GTA API key."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Humanitarian Data Exchange (OCHA): search datasets by keyword, country, organization, topic or "
                      "data series."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "N2YO: satellite TLEs, positions, visual and radio passes, and what is overhead a location."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "NASA Global Imagery Browse Services: imagery layer catalogue, layer details and time periods, and "
        "WMTS tiles for any location and date."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides government budget transparency scores, Open Budget Index (OBI), fiscal openness "
                      "rankings, and governance dimensions for countries globally."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "internationalbudget.org/api answers scripts with HTTP 403 and the IBPNetwork/obs-data repository "
        "is gone (HTTP 404), so scores, country, rankings, trends and regional cannot be read; only the "
        "static dimensions list works (checked 2026-12-28)"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Global geocoding, reverse geocoding, place search, address lookup via Nominatim public API (no "
                      "key, 1 req/sec policy)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Query OSM features — banks, ATMs, hospitals, airports, ports, industrial areas globally via "
                      "Overpass API (no key required)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Provides humanitarian crisis reports, disaster events, emergency job listings, training "
                      "opportunities, and related content from the ReliefWeb API."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "ReliefWeb API v2 only answers requests carrying an appname that ReliefWeb has approved; request "
                      "one (free) and store it as the credential."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Reporters Without Borders World Press Freedom Index: annual scores, ranks and the five context "
                      "indicators for 180 countries, read from RSF's official yearly CSV files (no key)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Sentinel Hub: satellite scene search by bounding box or point and processed imagery (true colour, "
        "NDVI and more)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "WMO OSCAR: satellites, instruments and the Earth-observation variables they measure."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "High-resolution population grids, demographic estimates, and urbanization data from the "
                      "University of Southampton WorldPop project REST API. The API (hub.worldpop.org/rest/data) is a "
                      "catalogue: each record describes one GeoTIFF dataset (id, year, country, DOI, download links); "
                      "the grids themselves are not returned as numbers."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Political stability, rule of law, corruption control, and regulatory quality via the World Bank "
                      "Worldwide Governance Indicators (WGI) API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "News & Alternative Data"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Latest news articles by company or symbol, by topic, or full article text — via GNews."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Repo commit activity, star history, contributor stats, language breakdown, trending repos. No key "
        "required (60 req/hr); GITHUB_TOKEN for 5000/hr."),
    QT_TRANSLATE_NOOP("CatalogTexts", "A token raises the limit from 60 to 5,000 requests per hour."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Various global price indices: Big Mac Index, Economist commodity indices, CPI comparisons, PPP "
                      "rates — fetched from public sources."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Open/free statistics portals: IndexMundi and other free stat aggregators for cross-country data "
                      "(no key required)."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Numbeo: Cost of living, quality of life, crime, healthcare, property prices by city/country (free "
        "key required via NUMBEO_API_KEY)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Daily/monthly page traffic for any article, top-1000 lists, project-level stats. No API key "
                      "required."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Academic & Research"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches research papers in finance, economics, machine learning, and quantitative finance from "
                      "the ArXiv API — full metadata and abstracts."),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "Fetches academic paper metadata, citations, and DOI resolution for 130M+ scholarly articles from "
        "the CrossRef API. Supports polite pool with email header."),
    QT_TRANSLATE_NOOP("CatalogTexts", "CROSSREF_EMAIL only joins the polite pool."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches community-published datasets from data.world covering finance, economics, ESG, "
                      "demographics, and more. Requires a free API token."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches research datasets in social science, economics, and public health from the Harvard "
                      "Dataverse repository."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches public finance, economics, and ML datasets from Kaggle — stock prices, economic "
                      "indicators, alternative data, and competitions."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "AI-powered academic search with citation graphs and paper recommendations for 200M+ papers from "
                      "the Semantic Scholar API."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Keyless calls are heavily rate-limited (HTTP 429)."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "World Values Survey: cross-national survey data on values, beliefs, norms from 100+ countries."),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Fetches open research data from Zenodo (CERN) — datasets, software, and papers across all "
                      "scientific disciplines. Supports optional access token for higher rate limits."),
    QT_TRANSLATE_NOOP("CatalogTexts", "Other"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Local"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Reads a data file on this computer as a typed table: CSV/TSV (delimiter, encoding and header "
                      "sniffed), JSON/NDJSON, Excel (.xlsx/.xlsm/.xls), Parquet and Arrow/Feather. Read-only; URLs and "
                      "network (UNC) paths are refused."),
    QT_TRANSLATE_NOOP("CatalogTexts", "YYYY-MM-DD"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "0900, 1200 or 1700: interbank rates at that hour; 1130: the banks' best counter rates"),
    QT_TRANSLATE_NOOP("CatalogTexts", "calendar years of decisions, this one included; 10 when empty"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated list"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "a day of the current week, 2026-11-17 or nov17.2026; default today (local time)"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "FRED series IDs, each its own argument (e.g. GDP UNRATE); up to two YYYY-MM-DD values among them "
        "are read as the start and end date"),
    QT_TRANSLATE_NOOP("CatalogTexts", "month, YYYY-MM"),
    QT_TRANSLATE_NOOP("CatalogTexts", "free text"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated BLS series IDs, e.g. CUUR0000SA0,LNS14000000"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "portal code: ar Argentina, au Australia, cl Chile, ie Ireland, it Italy, lv Latvia, mx Mexico, nl "
        "Netherlands, si Slovenia, uk United Kingdom, uy Uruguay"),
    QT_TRANSLATE_NOOP("CatalogTexts", "publisher id or name, see publishers"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Eurostat dataset code, e.g. nama_10_gdp"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated dimension=value pairs, e.g. geo=DE,unit=CP_MEUR"),
    QT_TRANSLATE_NOOP("CatalogTexts", "only the most recent N periods"),
    QT_TRANSLATE_NOOP("CatalogTexts", "search text; empty lists recent datasets"),
    QT_TRANSLATE_NOOP("CatalogTexts", "results to return"),
    QT_TRANSLATE_NOOP("CatalogTexts", "search text"),
    QT_TRANSLATE_NOOP("CatalogTexts", "lon"),
    QT_TRANSLATE_NOOP("CatalogTexts", "first year, quarter or month: 2010, 2010-Q1, 2010-01"),
    QT_TRANSLATE_NOOP("CatalogTexts", "last year, quarter or month: 2010, 2010-Q1, 2010-01"),
    QT_TRANSLATE_NOOP("CatalogTexts", "three-letter codes, + between several: USA+GBR; ALL for every country"),
    QT_TRANSLATE_NOOP("CatalogTexts", "A annual, Q quarterly, M monthly"),
    QT_TRANSLATE_NOOP("CatalogTexts", "total, men, women"),
    QT_TRANSLATE_NOOP("CatalogTexts", "a code from list_age_codes; 15 and over by default"),
    QT_TRANSLATE_NOOP("CatalogTexts", "local currency, US dollars, 2021 PPP dollars"),
    QT_TRANSLATE_NOOP("CatalogTexts", "OCU_ISCO08 every group, OCU_ISCO08_TOTAL the total, or one code"),
    QT_TRANSLATE_NOOP("CatalogTexts", "ECO_ISIC4 every section, ECO_SECTOR broad sectors, _T the total, or one code"),
    QT_TRANSLATE_NOOP("CatalogTexts", "STE_ICSE93 every status, _T the total, or one code"),
    QT_TRANSLATE_NOOP("CatalogTexts", "three-letter code, e.g. USA"),
    QT_TRANSLATE_NOOP("CatalogTexts", "three-letter code, e.g. USA; every country when empty"),
    QT_TRANSLATE_NOOP("CatalogTexts", "ISO3 country code, e.g. USA"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "entity name or ISO3 code ('United States', 'USA', 'World'); 'all' = every entity"),
    QT_TRANSLATE_NOOP("CatalogTexts", "first year (inclusive)"),
    QT_TRANSLATE_NOOP("CatalogTexts", "last year (inclusive)"),
    QT_TRANSLATE_NOOP("CatalogTexts", "name or indicator number"),
    QT_TRANSLATE_NOOP("CatalogTexts", "JSON"),
    QT_TRANSLATE_NOOP("CatalogTexts", "sexes"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "indicator codes (ROFST..., NERA..., CR..., SE..., UIS....) and ISO3 geo-unit codes in any order, "
        "each its own argument"),
    QT_TRANSLATE_NOOP("CatalogTexts", "first year"),
    QT_TRANSLATE_NOOP("CatalogTexts", "last year"),
    QT_TRANSLATE_NOOP("CatalogTexts", "data release version (see list_versions)"),
    QT_TRANSLATE_NOOP("CatalogTexts", "ISO3 country codes, each its own argument"),
    QT_TRANSLATE_NOOP("CatalogTexts", "UIS indicator code, e.g. CR.1"),
    QT_TRANSLATE_NOOP("CatalogTexts", "UIS region id (see list_geo_units)"),
    QT_TRANSLATE_NOOP("CatalogTexts", "indicator codes, each its own argument"),
    QT_TRANSLATE_NOOP("CatalogTexts", "HS version, see qr_hs_versions"),
    QT_TRANSLATE_NOOP("CatalogTexts", "WTO timeseries indicator code, e.g. TP_A_0010"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated reporter codes or all"),
    QT_TRANSLATE_NOOP("CatalogTexts", "e.g. 2020-2023 or default"),
    QT_TRANSLATE_NOOP("CatalogTexts", "1 English, 2 French, 3 Spanish"),
    QT_TRANSLATE_NOOP("CatalogTexts", "index symbol, e.g. SPX"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "a market (gold, crude_oil, euro) or its CFTC code (088691); search_cot_markets lists them"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "legacy, disaggregated (commodities), financial or supplemental; empty: the market's detailed "
                      "report"),
    QT_TRANSLATE_NOOP("CatalogTexts", "true: futures only; otherwise futures and options combined"),
    QT_TRANSLATE_NOOP("CatalogTexts", "most rows to return, newest first; 1000 when empty"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated markets or CFTC codes"),
    QT_TRANSLATE_NOOP("CatalogTexts", "number of weekly reports; 52 when empty"),
    QT_TRANSLATE_NOOP("CatalogTexts", "ticker, e.g. AAPL - give symbol or cik"),
    QT_TRANSLATE_NOOP("CatalogTexts", "SEC CIK number - give symbol or cik"),
    QT_TRANSLATE_NOOP("CatalogTexts", "SEC CIK number, e.g. 320193"),
    QT_TRANSLATE_NOOP("CatalogTexts", "year, YYYY"),
    QT_TRANSLATE_NOOP("CatalogTexts", "year, from 1940; the last complete month when empty"),
    QT_TRANSLATE_NOOP("CatalogTexts", "month, 1 to 12"),
    QT_TRANSLATE_NOOP("CatalogTexts", "an id from datasets, e.g. reanalysis-era5-single-levels"),
    QT_TRANSLATE_NOOP("CatalogTexts", "first date: 2020, 2020-06 or 2020-06-15"),
    QT_TRANSLATE_NOOP("CatalogTexts", "last date: 2020, 2020-06 or 2020-06-15"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated integers"),
    QT_TRANSLATE_NOOP("CatalogTexts", "latitude in decimal degrees, e.g. 40.71"),
    QT_TRANSLATE_NOOP("CatalogTexts", "longitude in decimal degrees, e.g. -74.01"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated Open-Meteo hourly variables, e.g. temperature_2m,precipitation"),
    QT_TRANSLATE_NOOP("CatalogTexts", "comma-separated Open-Meteo daily variables"),
    QT_TRANSLATE_NOOP("CatalogTexts",
                      "Quick Stats parameter/value pairs, each its own argument: commodity_desc CORN year 2023"),
    QT_TRANSLATE_NOOP("CatalogTexts", "YYYYMMDD"),
    QT_TRANSLATE_NOOP(
        "CatalogTexts",
        "absolute path of a .csv/.tsv/.txt/.json/.ndjson/.jsonl/.xlsx/.xlsm/.xls/.parquet/.arrow/.feather "
        "file"),
    QT_TRANSLATE_NOOP("CatalogTexts", "rows to return, 1-100000"),
    QT_TRANSLATE_NOOP("CatalogTexts", "Excel worksheet name or 1-based number; empty = the first sheet"),
    QT_TRANSLATE_NOOP("CatalogTexts", "absolute path of the data file"),
};
} // namespace

QString catalog_text(const QString& english) {
    if (english.isEmpty())
        return english;
    return QCoreApplication::translate("CatalogTexts", english.toUtf8().constData());
}

} // namespace fincept::i18n
