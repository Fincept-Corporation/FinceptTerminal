# DataHub Topic Registry

Canonical list of every hub topic family, its owning producer, TTL, and refresh policy. Finalised in Phase 10 — current contents are the working registry as producers land phase-by-phase.

Topic segments separate with `:`. The first segment is the domain; subsequent segments are domain-specific keys (symbol, provider, series id, …). In code a pattern may end in `*`, which stands for the rest of the topic, colons included; `*` anywhere else has no meaning.

How to read the tables:

- **TTL** — how long a value counts as fresh. After that the hub asks the producer again while someone is subscribed, and a new subscriber waits for a fresh value. A producer can give a single value a lifetime of its own; the notes say where.
- **Min interval** — the shortest time between two requests to the producer for one topic (`request(…, force=true)` ignores it).
- **Push-only** — the producer publishes when it has something; the hub never asks. A new subscriber gets the last value whatever its age. The TTL then only says how long an unwatched value is kept (ten times the TTL, at least 5 min).
- **Refresh timeout** — a request that is not answered within it counts as failed and subscribers are told. 30 s unless noted.
- **After a failure** the last value stays, `subscribe_errors()` slots get the reason, and the hub tries again after 2, 5, 15 and 60 s, then every 5 min. Without an internet connection the reason is the same for every topic ("No internet connection since 10:42") and the next try is 5 min away. When the connection is back, and when the computer wakes, everything that failed is refreshed at once (`services/connectivity/NetworkMonitor.h`).
- A topic without a policy has a TTL of 30 s and a min interval of 5 s. A policy set for one exact topic comes before pattern policies; of several matching patterns the one registered first applies.

## Market data (Phase 2 / 3)

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `market:quote:<sym>` | `MarketDataService` | 30 s while the venue trades | 2 s | Payload: `QuoteData`. Moscow (`.ME`) comes from the exchange itself, and for users in mainland China most symbols come from Tencent (`scripts/local_prices.py`); `QuoteData::source` names them. Before and after the regular session, and while a delayed feed catches up with its end: 60 s. Closed venue: until its next session change (30 s to 12 h), or 15 min when the venue is not in the session table. A saved quote that could not be refreshed (`QuoteData::stale`): 60 s. Where Yahoo Finance has no price, a connected broker or a data provider stands in (`QuoteData::source`): 60 s, and a broker's feed as it comes, at most every 2 s. `pause_when_inactive`. Refresh timeout 130 s. |
| `market:sparkline:<sym>` | `MarketDataService` | 10 min | 30 s | Hourly closes of the last five days (`QVector<double>`). Closed venue: until its next session change (1 min to 12 h). Saved bars that could not be refreshed: 5 min. `pause_when_inactive`. Refresh timeout 5 min. |
| `market:history:<sym>:<period>:<interval>` | `MarketDataService` | 30 min | 60 s | Bars (`QVector<HistoryPoint>`), adjusted for splits and dividends; `HistoryPoint::as_traded()` gives the prices. Intraday bars: about one bar (1 to 15 min). Daily and longer bars of a closed venue: until it opens again (at most 12 h). Saved bars that could not be refreshed: at most 5 min. `MarketDataService::series_source(topic)` names who they are from when Yahoo Finance had none. Refresh timeout 5 min. |
| `market:info:<sym>` | `MarketDataService` | 4 h | 10 min | Company profile, ratios and dates (`InfoData`). Fetched in groups one after another, hence a refresh timeout of 5 min. |
| `diag:market_data` | `MarketDataService` | 1 h (push-only) | — | Request counters since the start (`QVariantMap`), every 10 min, for the DataHub inspector. |

**When Yahoo Finance has no price** (it does not answer, limits us, or does not know the symbol), `MarketDataService` asks others and publishes what they have on the same topics (`services/markets/MarketFallback.h`). First a signed-in Indian broker whose instrument list has the listing; its feed is followed until Yahoo is back. Then the data providers the user has a key for: Finnhub, Twelve Data, Tiingo, Massive (Polygon). Order and switches are under Settings › Data Sources. A price is taken only when it is newer, in the same currency, and not so far from the last close that it must be another share or from before a split. Charts come from Twelve Data and Tiingo, on the basis `HistoryPoint` documents. Fundamentals (`market:info:*`) have no stand-in.

## WebSocket streams (Phase 4)

Producer changed to `ExchangeSessionManager` with the multi-broker refactor
(Phase 2). Sessions (one per exchange, kept warm for the app lifetime) hand
fan-out data to the manager via `SessionPublisher`; the manager is the sole
hub registrant for `ws:<exchange>:*`.

| Pattern | Producer | TTL | Notes |
|---|---|---|---|
| `ws:kraken:ticker:<pair>` | `ExchangeSessionManager` | push-only | Coalesced 50 ms (hub latest-wins). Payload `TickerData` |
| `ws:kraken:orderbook:<pair>` | `ExchangeSessionManager` | push-only | Coalesced 100 ms (hub latest-wins — every message is a full top-N snapshot). Payload `OrderBookData` |
| `ws:kraken:trades:<pair>` | `ExchangeSessionManager` | push-only | **Batched, never latest-wins.** The manager accumulates prints for ≤ 100 ms and publishes ONE `QVector<TradeData>` per window, in arrival order (no print is dropped). Subscribers must accept the vector; a bare `TradeData` is still tolerated by the in-tree consumers |
| `ws:kraken:ohlc:<pair>:<interval>` | `ExchangeSessionManager` | push-only | Collapsed by the manager over a ≤ 100 ms window to the last update **per bar timestamp**, then one `Candle` publish per bar in arrival order — a bar's final update survives the next bar opening inside the window (hub latest-wins would drop it) |
| `ws:<exchange>:*` | `ExchangeSessionManager` | push-only | Every other exchange of `supported_exchange_ids()` (Hyperliquid, Binance, …): same sub-families and policies as Kraken. Sizes of the book, trades and candles are in coins on every one of them, also where the exchange counts contracts. |
| `crypto:perpetuals:<exchange>` | `services::crypto::PerpetualsProducer` | 60 s | `PerpetualList`: every live perpetual of the exchange with its funding (and how often it is paid), open interest in coins and money, price and 24 h volume. min_interval 30 s, refresh_timeout 65 s (several long lists, read by the daemon on a worker of their own so that no order waits). A venue without such a list (Kraken, Coinbase, HTX, Crypto.com) answers with an error, kept for 15 min. Subscribed by the FUNDING page of Crypto Trading while it is shown |
| `prediction:polymarket:price:<asset_id>` | `PolymarketWebSocket` | push-only | Coalesced 100 ms (latest-wins; payload is a `double` 0..1). Was `polymarket:price:*` before the prediction-markets refactor |
| `prediction:polymarket:orderbook:<asset_id>` | `PolymarketWebSocket` | push-only | Coalesced 100 ms (latest-wins; payload is the full patched book). Was `polymarket:orderbook:*` before the prediction-markets refactor |
| `prediction:kalshi:price:<ticker>:<side>` | `KalshiWsClient` | push-only | Coalesced 100 ms (latest-wins). `<side>` is `yes` or `no`. Requires credentials — streaming activates in Phase 7 |
| `prediction:kalshi:orderbook:<ticker>:<side>` | `KalshiWsClient` | push-only | Coalesced 100 ms (latest-wins). Kalshi REST returns yes+no bids only; asks synthesised client-side |
| `prediction:kalshi:trade:<ticker>` | `KalshiWsClient` | — | Published per trade (`PredictionTrade`); no policy is registered, so it is never coalesced. Not in the producer's `topic_patterns()` |

## Prediction markets — REST snapshots

| Pattern | Producer | TTL | Min interval | push_only | Notes |
|---|---|---|---|---|---|
| `prediction:kalshi:market:<ticker>` | `KalshiMarketProducer` | 30 s | 10 s | no | Keyless (public Kalshi REST, no credentials). Each `refresh()` turns every due topic into ONE `GET /markets?tickers=A,B,…` (chunked at 100 tickers; 15 s transfer timeout, `refresh_timeout_ms` 20 s; producer paced at 2 req/s) via `KalshiRestClient::fetch_markets_by_tickers()`, a callback-only method, so none of it reaches the `KalshiAdapter` signals the Prediction Markets screen listens to. Payload: `PredictionMarket` (`outcomes[0].price` = YES bid) with extras `last_price_dollars`, `yes_ask_dollars`, `previous_price_dollars` / `previous_yes_bid_dollars` / `previous_yes_ask_dollars` (24 h ago), `status`, `result`, `yes_sub_title`. Errors are `publish_error` with a `[CODE] ` prefix: `[NOT_FOUND]` (Kalshi returned no market for the ticker — retrying cannot help), `[INVALID]` (empty ticker or one containing `,`), `[REQUEST_FAILED]` (network / HTTP / parse failure, sent to every ticker of the batch). A standalone singleton registered by `KalshiAdapter::ensure_registered_with_hub()` and on demand by consumers. Consumed by the dashboard `KalshiPricesWidget`. |

## News (Phase 5)

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `news:general` | `NewsService` | 5 min | 30 s | Coalesced 250 ms (progressive publish) |
| `news:symbol:<sym>` | `NewsService` | 5 min | 30 s | Filtered slice of news:general |
| `news:category:<cat>` | `NewsService` | 5 min | 30 s | Category strings from NewsArticle |
| `news:cluster:<id>` | `NewsService` | push-only | — | Reserved for server-assigned clusters; nothing publishes it yet |

## Calendars

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `calendar:company:<sym>` | `CompanyDatesService` | 12 h | 10 min | Next earnings, ex-dividend and dividend payment day of a company (`services::equity::CompanyDates`), from Yahoo Finance, free. The companies asked for within 400 ms go into one run (at most 100). Earnings days come for all of them at once; dividend days are looked up for 20 companies a run, 20 s apart, so a payload may first say `Dividends::Pending` and be published again. A failed look-up is kept for 1 h only. A symbol Yahoo does not know: error, asked again after 12 h. Refresh timeout 5 min. Subscribed by Calendars › My names while it is on screen, and by `CalendarReminderService` for the companies a reminder needs. |
| `econ:econ_calendar:week` | `EconomicsService` | 1 h | 60 s | Every event of Forex Factory's free weekly file (`economic_calendar.py week`), subscribed by Calendars › This week. One of the `econ:<source>:<request_id>` topics below. |

## Economics (Phase 6)

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `econ:<source>:<request_id>` | `EconomicsService` | 1 h | 60 s | `source` = fred, worldbank, imf, oecd, etc. Refresh timeout 6 min (a script may run for 5). |
| `market:listings:<VENUE>` | `ExchangeListings` | 24 h | 10 min | An exchange's own list of shares and funds (`ExchangeListingBookPtr`), from `exchange_listings.py`. The service itself follows the venues of the user's country; none for the US and India. The last list is kept in `cache/listings`. Last list of a source that is down: 1 h. After an error: 1 h, or 12 h for `not_available`. Refresh timeout 6 min. |
| `econ:country:snapshot_<ISO2>`, `econ:country:curve_<ISO2>` | `EconomicsService` | 1 h | 60 s | The economy of one country and its government yield curve from official sources (`country_macro.py`; the script keeps its answers for up to 12 h). Built with `CountryMacroTopics.h`, read with `CountryMacro.h`. Used by Dashboard › Macro series and Yield curve, Economics › By Country and Portfolio › Economics. |
| `econ:exchange_filings:filings_<sym>` | `EconomicsService` | 1 h | 60 s | What a company listed outside the US and India published at its own exchange (`exchange_filings.py latest <sym> --limit 60`), read by `services/equity/ExchangeFilings.h`. `{"ok": false, "message", "link"}` is an answer too: no list, and the page that has it. Subscribed by Equity Research › Filings while it is on screen. |
| `econ:fincept:upcoming_events` | `MacroCalendarService` | 15 min | 5 min | HTTP-backed (`<api_base_url>/macro/upcoming-events?limit=200`); every fetch may cost a credit. Refresh timeout 60 s. Payload: `QJsonArray` of `{event, country, date, time, importance, actual, forecast, previous}`. Consumed by the dashboard `EconomicCalendarWidget`. |
| `dbnomics:<provider>:<dataset>:<series>` | `DBnomicsService` | 1 h | 60 s | Observations endpoint only. Refresh timeout 60 s. |
| `govdata:<provider>:<request_id>` | `GovDataService` | 1 h | 60 s | Gov open-data APIs. Refresh timeout 6 min (a script may run for 5). |

## Python data connectors (catalogue)

| Pattern | Producer | TTL | Min interval | push_only | Notes |
|---|---|---|---|---|---|
| `connector:<name>:<command>:<args-hash>` | `ConnectorService` | 15 min (per-connector `ttl_sec` override from `resources/data_connectors.json`, e.g. 60 s for quote connectors) | 5 s | no | One topic per distinct request to a catalogue connector (`<name>` = catalogue/MCP name such as `data_fred`). `<args-hash>` = first 16 hex chars of SHA-1 over the args joined with U+001F, or `_` when there are no args. Published on every successful run from any caller (Data Sources › CATALOG, MCP `data_*` tools, workflow data-source nodes); failures `publish_error`. Payload: `QJsonObject {connector, command, args[], fetched_at (ISO UTC), duration_ms, rows, data}` where `data` is the script's full JSON. `refresh()` replays a request it has seen; a never-run topic is only replayable when it has no args (`_`). `refresh_timeout_ms` = run watchdog (120 s) + 15 s. Producer paced at 2 req/s; identical in-flight requests are de-duplicated. |

## Data mapping

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `mapping:<mapping_id>` | `MappingRunner` (publishes only; no producer or policy is registered) | 30 s (default) | — | One publish per stored run. Shape: `{mapping_id, revision, schema, columns[], types, rows[], error_cells, produced_at}`. The hub cannot refresh it: read an older result from the mapped dataset, not from the hub. |

## Algo engine

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `algo:state:<deployment_id>` | `AlgoEngineProducer` | push-only | — | A deployment changed its state. Payload: the status text (`QString`). |
| `algo:metrics:<deployment_id>` | `AlgoEngineProducer` | push-only | — | Payload: `AlgoMetrics`. Coalesced 1 s (latest wins). Dropped when the last subscriber leaves. |
| `algo:trade:<deployment_id>` | `AlgoEngineProducer` | push-only | — | One publish per fill. Payload: `AlgoTradeRecord`. Dropped when the last subscriber leaves. |

## Broker account streams (Phase 7)

Topic shape: `broker:<broker_id>:<account_id>:<channel>[:<sym>]`. When a
caller has no explicit account id, it passes `default` — single-account
and multi-account code paths share one format. Build topics via
`fincept::trading::broker_topic()` in `src/trading/BrokerTopic.h`.

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `broker:<broker>:<account>:positions` | `DataStreamManager` | 5 s | 3 s | Open positions (`QVector<BrokerPosition>`) |
| `broker:<broker>:<account>:orders` | `DataStreamManager` | 5 s | 3 s | Order book (`QVector<BrokerOrderInfo>`) |
| `broker:<broker>:<account>:balance` | `DataStreamManager` | 30 s | 10 s | Cash + margin (`BrokerFunds`) |
| `broker:<broker>:<account>:holdings` | `DataStreamManager` | 30 s | 10 s | Long-term holdings (`QVector<BrokerHolding>`) |
| `broker:<broker>:<account>:quote:<sym>` | `DataStreamManager` | push-only | — | Every quote of the account's stream, live or polled (`BrokerQuote`). Subscribing adds the symbol to the stream. |

A broker that counts calls against a daily allowance its orders need too
(`BrokerProfile::quotes_per_minute` set, e.g. ICICI) is asked less often:
positions and orders 60 s / 30 s, balance and holdings 5 min / 60 s.

`DataStreamManager` is the sole broker producer; it publishes alongside the
per-account signals. The policies are set per account when its stream is
created.

## Geopolitics / Maritime / Corporate (Phase 8)

### Geopolitics

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `geopolitics:events` | `GeopoliticsService` | 30 min | 5 min | Conflict monitor news events (default params). Payload: `EventsPage` (events sorted newest-first + pagination + credits metering; each fetch costs ~3 credits, so the TTL follows the source's ~30-min update cadence). Only an unfiltered first-page fetch publishes here; filtered/paged Monitor queries are delivered to their caller via `events_loaded` and matched by `EventsPage::request_key`. |
| `geopolitics:countries` | `GeopoliticsService` | 6 h | 60 s | Unique country list w/ event counts |
| `geopolitics:categories` | `GeopoliticsService` | 6 h | 60 s | Unique event category list |
| `geopolitics:cities` | `GeopoliticsService` | 6 h | 60 s | Cities with extracted coordinates |
| `geopolitics:hdx:<context>` | `GeopoliticsService` | 1 h (push-only) | — | `<context>` = conflicts, humanitarian, country:<iso>, topic:<slug>, search:<q>. User-invoked: the hub does not refresh it. |
| `geopolitics:trade:<kind>` | `GeopoliticsService` | 15 min (push-only) | — | `<kind>` = benefits, restrictions, blocs, barrier |
| `geopolitics:relationship_graph:<ticker>` | `RelationshipMapService` | 6 h | 2 min | yfinance-backed corporate relationship snapshot. Refresh timeout 210 s (the script's own limit plus the wait for a free process). |

### Maritime

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `maritime:vessel:<imo>` | `MaritimeService` | 10 min | 60 s | Single vessel position, one credit per refresh. Payload: `VesselData`. Refresh timeout 60 s. |
| `maritime:vessels:multi` | `MaritimeService` | 10 min (push-only) | — | Multi-vessel batch (caller supplies IMOs). Payload: `VesselsPage` (vessels + found_count + not_found list + credits metering). User-invoked — hub does not auto-refresh. |
| `maritime:vessels:area` | `MaritimeService` | 10 min (push-only) | — | Area-search bounding box. Payload: `VesselsPage` (vessels sorted newest-first, total_count, credits metering). User-invoked. |
| `maritime:history:<imo>` | `MaritimeService` | 30 min | 5 min | Vessel route history, five credits per refresh. Payload: `VesselHistoryPage` (history sorted newest-first + total_records + credits metering). Refresh timeout 60 s. |
| `maritime:health` | `MaritimeService` | 5 min | 60 s | Marine API health check. Refresh timeout 60 s. |
| `maritime:ports:<search>` | `PortsCatalog` | 7 days (push-only) | — | Result of a port search the user started (Wikidata). The hub does not refresh it. |

### M&A Analytics

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `ma:<context>` | `MAAnalyticsService` | 2 min (push-only) | — | `<context>` follows the service method (e.g. `ma:dcf`, `ma:accretion_dilution`, `ma:lbo_returns`). All analytics take caller-supplied params — hub cannot re-run them, so topics are push-only. Callers must drive refresh through the existing method API. |

## AI / Agents / LLM (Phase 9)

Push-only topic families published by `AgentService` and `LlmService`. These topics are **per-run disposable** — the producer calls `DataHub::retire_topic(...)` on completion so cached state is released back to the hub. Subscribers attached via `subscribe(owner, ...)` remain attached across retirement and will receive the next publish normally.

### Agent execution

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `agent:output:<run_id>` | `AgentService` | 10 min (push-only) | — | Final result payload for a run. Retired on completion. Shape: `{request_id, success, response, error, execution_time_ms, final}`. |
| `agent:stream:<run_id>` | `AgentService` | 5 min (push-only, coalesce 50 ms) | — | Token firehose from streaming runs. Shape: `{request_id, token}`. |
| `agent:status:<run_id>` | `AgentService` | 5 min (push-only, coalesce 100 ms) | — | Thinking/tool-call narration. Shape: `{request_id, status}`. |
| `agent:routing:<run_id>` | `AgentService` | 10 min (push-only) | — | One-shot routing decision. Shape: `{request_id, success, agent_id, intent, confidence}`. |
| `agent:error:<context>` | `AgentService` | 2 min (push-only) | — | Error stream keyed by context (discover_agents, create_plan, etc.). Shape: `{context, message}`. |
| `task:event:<task_id>` | `AgentService` | 10 min (push-only, coalesce 50 ms) | — | Events of one agent task as the runner reports them (`{kind, …}`). Retired after `done`, `error` or `cancelled`. |

### LLM session stream

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `llm:session:<session_id>:stream` | `LlmService` | 5 min (push-only, coalesce 50 ms) | — | Shadow publish of every streaming chunk from `chat_streaming()`. Shape: `{session_id, chunk, done}`. Session id is generated per-call. Topic retired on `done=true`. |

### Access for agents

There are no DataHub tools for agents any more (the `datahub_*` tools went with the per-screen MCP tools). An agent reads live values where a person does, in the UI, through the core tools (`src/mcp/core/`), and runs the data scripts with the `python` tool.

## Crypto / on-chain (Phase 10)

The Crypto Center owns a small set of topics for the user's connected Solana wallet. Read-only data flows through the hub. Transaction-signing paths (Phase 2 swap) **do not** go through the hub — they're one-shot user actions handled by `WalletService` + `WalletTxBridge` directly.

### Wallet balances

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `wallet:balance:<pubkey>` | `WalletBalanceProducer` | 30 s (poll) / push-only (stream) | 10 s (poll) / — (stream) | Two refresh modes, switched at runtime via SecureStorage `wallet.balance_mode` (`poll` / `stream`). **Phase 2 §2A.5 carries every SPL token the wallet holds**, not just $FNCPT. Polling uses Solana RPC `getBalance` + `getTokenAccountsByOwner` (programId-filtered, no mint filter) + `TokenMetadataService::lookup` for symbol/name/icon. Streaming opens a per-pubkey WebSocket to the RPC `wss://` endpoint and `accountSubscribe`s on the wallet pubkey for SOL changes; non-SOL tokens are bootstrapped via REST and re-seeded on a 30 s heartbeat. Stream policy: `push_only=true`, `coalesce_within_ms=250`. Shape: `WalletBalance{pubkey_b58, sol_lamports, tokens: QVector<TokenHolding{mint, symbol, name, amount_raw, decimals, verified, icon_url}>, ts_ms}`. Legacy back-compat accessors `fncpt_holding()` / `fncpt_ui()` / `fncpt_decimals()` are exposed on `WalletBalance` for callers that still want FNCPT specifically. Endpoint priority: `solana.rpc_url` SecureStorage override → Helius (`solana.helius_api_key`) → public mainnet RPC (`https`/`wss` derived). |

### Token price

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `market:price:token:<mint>` | `TokenPriceProducer` | 60 s | 30 s | Jupiter Lite Price API (`lite-api.jup.ag/price/v3`). One batched call per refresh covers every mint that has at least one subscriber: `?ids=<m1>,<m2>,…`. Coalesce 250 ms across rapid subscribe events (panel re-subscribes on every balance update). `<mint>` accepts wrapped-SOL (`So111…1112`) for native SOL pricing. Shape: `TokenPrice{mint, usd, sol, ts_ms, valid}`. The `sol` field is FNCPT-priced-in-SOL when the SOL mint is part of the same batch; 0 otherwise. |
| `market:price:fncpt` | `TokenPriceProducer` | 60 s | 30 s | **Deprecated alias** for `market:price:token:9LUqJ5aQTjQiUCL93gi33LZcscUoSBJNhVCYpPzEpump`. Kept for one phase so existing subscribers (Phase 1's HoldingsBar, BalancePanel, SwapPanel) keep working without churn. Removed in Phase 3 cleanup; new subscribers should use `market:price:token:<mint>` directly. Shape: `TokenPrice` (legacy `FncptPrice` is a typedef alias). |

### Wallet activity (Phase 2)

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `wallet:activity:<pubkey>` | `WalletActivityProducer` | 30 s | 10 s | Last 50 parsed wallet operations. Helius parsed-transactions endpoint (`api.helius.xyz/v0/addresses/<pk>/transactions?limit=50`) when the user has a Helius key in `solana.helius_api_key`; falls back to raw `getSignaturesForAddress` (signatures only) when no key is configured. Shape: `vector<ParsedActivity{ts, kind, asset, amount, signature, status}>` where `kind` ∈ `{SWAP, RECEIVE, SEND, OTHER}`. |

### Fee discount eligibility (Phase 2)

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `billing:fncpt_discount:<pubkey>` | `FeeDiscountService` | 60 s | 15 s | Derived from `wallet:balance:<pubkey>`, no fetch of its own: the service subscribes to the user's balance topic internally and republishes eligibility. Shape: `FncptDiscount{eligible, threshold_raw, threshold_decimals, applied_skus}`. Threshold + applied SKUs come from `services/billing/FeeDiscountConfig.h`; defaults to **1,000 $FNCPT → 30 % off** for AI reports, deep backtests, premium screens. |

> **Phase 2 swap path is not a hub topic.** `PumpFunSwapService::build_swap()` is a one-shot, user-initiated HTTP POST to `pumpportal.fun/api/trade-local` that returns an unsigned versioned-tx body. There's no debounce-coalesce or cache-coherence value to pushing it through DataHub; the result is fed directly into `WalletService::sign_and_send()`. See `plans/crypto-center-phase-2.md` D1.

> **Burn deferred to Phase 5.** Phase 2 ships BUY and SELL only. Real burns (with on-chain receipt) move into Phase 5 alongside the buyback-worker design. No `wallet:burn_receipt:*` topic in Phase 2.

### Buyback & burn dashboard (Phase 5)

Terminal-wide topics — same numbers shown to every user, no `<pubkey>` segment. Driven by the Fincept-operated buyback worker (`services/buyback-worker/`) which tallies revenue, executes Jupiter buys, and burns the bought $FNCPT via SPL Token `burn_checked` from the treasury account, then publishes per-epoch summaries to a Fincept HTTP endpoint configured via SecureStorage `fincept.treasury_endpoint`. Until the endpoint is configured, the producers ship a built-in mock payload (each POD carries `is_mock=true`); the dashboard reads "DEMO" in the head pill.

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `treasury:buyback_epoch` | `BuybackBurnService` | 60 s | 30 s | Current epoch summary. Shape: `BuybackEpoch{epoch_no, start/end_ts_ms, revenue_total/subs/predmkt/misc_usd, buyback_usd, staker_yield_usd, treasury_topup_usd, fncpt_bought/burned_raw, fncpt_decimals, avg_buy_price_usd, burn_signature, is_mock}`. The three USD splits (`buyback`, `staker_yield`, `treasury_topup`) implement the plan §5.4 50/25/25 distribution; the worker chooses the actual percentages per epoch. `burn_signature` is base58 — `BuybackBurnPanel` opens it on Solscan. |
| `treasury:burn_total` | `BuybackBurnService` | 5 min | 60 s | All-time totals. Shape: `BurnTotal{total_burned_raw, supply_remaining_raw, decimals, spent_on_buyback_usd, is_mock}`. |
| `treasury:supply_history` | `BuybackBurnService` | 1 h | 5 min | 12-month time-series for the supply chart. Shape: `QVector<SupplyHistoryPoint{ts_ms, total_raw, circulating_raw, burned_raw, decimals, is_mock}>` (`is_mock` marks the built-in demo series; the chart's DEMO pill reads it). Producer publishes the whole vector on every refresh; subscribers (`SupplyChartPanel`) replace the series wholesale. |
| `treasury:reserves` | `TreasuryService` | 5 min | 60 s | Current SOL + USDC holdings of the treasury multisig. Source: `SolanaRpcClient::get_sol_balance` + `get_token_balance(USDC mint)` against the pubkey in SecureStorage `fincept.treasury_pubkey`. SOL→USD price is peeked from `market:price:token:<wSOL>` so we don't double-fetch. Shape: `TreasuryReserves{pubkey_b58, sol_lamports, usdc_amount, sol_usd_price, total_usd, multisig_label, multisig_url, is_mock}`. |
| `treasury:runway` | `TreasuryService` | 5 min | 60 s | Months of runway at current burn. Computed as `total_usd / monthly_opex_usd`; opex from SecureStorage `fincept.treasury_monthly_opex_usd` (default $100k). Shape: `TreasuryRunway{total_usd, monthly_opex_usd, months, is_mock}`. Re-derived in lock-step with `treasury:reserves`. |

### STAKE / veFNCPT / tier system (Phase 3)

veFNCPT lock surface for the STAKE tab. Staking is **not live** in this release: there is no on-chain lock program and no yield endpoint, so `StakingService`/`RealYieldService` publish an error (`publish_error`) instead of payloads, and the panels show the lock UI as a calculator with LOCK disabled ("COMING SOON"). Nothing here gates features.

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `wallet:locks:<pubkey>` | `StakingService` | 60 s | 30 s | Vector of `LockPosition{position_id, amount_raw, decimals, lock_start_ts, unlock_ts, duration_secs, weight_raw, lifetime_yield_usdc}`. Staking not live → `publish_error` (no demo positions). |
| `wallet:vefncpt:<pubkey>` | `StakingService` | 60 s | 30 s | Aggregate weight + projected next-period yield. Shape: `VeFncptAggregate{pubkey_b58, total_weight_raw, decimals, position_count, projected_next_period_yield_usdc}`. Staking not live → `publish_error`. |
| `wallet:yield:<pubkey>` | `RealYieldService` | 5 min | 60 s | Realised USDC yield. Shape: `YieldSnapshot{pubkey_b58, lifetime_usdc, last_period_usdc, last_period_end_ts}`. Real path: `<endpoint>/yield/<pubkey>`; no endpoint configured → `publish_error` (no derived demo numbers). |
| `treasury:revenue` | `RealYieldService` | 1 h | 5 min | Terminal-wide weekly revenue bucket. Shape: `TreasuryRevenue{period_start_ts, period_end_ts, total_usd, is_mock}`. Used by `LockPanel` for "EST. YIELD" before lock-creation; also feeds the Phase 5 dashboard's revenue breakdown. Bucketed weekly to match the buyback worker's epoch cadence. |
| `billing:tier:<pubkey>` | `TierService` | 60 s | 15 s | Derived from `wallet:vefncpt:<pubkey>`; republished whenever weight changes. Shape: `TierStatus{pubkey_b58, tier (Free/Bronze/Silver/Gold), weight_raw, next_threshold_raw, decimals}`. Thresholds in `services/billing/TierConfig.h` (100 / 1k / 10k veFNCPT). Display only — tiers are planned benefits and gate nothing. |

### Internal prediction markets (Phase 4)

Reserved topic family for the `FinceptInternalAdapter` matching engine. Topics are policy-registered at adapter startup, but **no producer publishes to them yet**: the adapter ships in **demo mode** (curated 3-market dataset emitted via Qt signals only) until `fincept.markets_endpoint` is configured *and* the `fincept_market` Anchor program (`solana/programs/fincept_market/`, separate repo) is deployed.

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `prediction:fincept:markets` | `FinceptInternalAdapter` (planned) | 30 s | 10 s | Curated/live market list. Shape: `QVector<PredictionMarket>` (same shape as `prediction:polymarket:markets`). Fields: `key`, `question`, `category`, `volume`, `outcomes` (binary YES/NO with prices in [0,1]), `end_date_iso`. Demo dataset emitted via `markets_ready` signal; topic publishing waits on the matching engine. |
| `prediction:fincept:orderbook:<asset_id>` | `FinceptInternalAdapter` (planned) | 5 s | 1 s | Per-asset order book. Shape: `PredictionOrderBook{asset_id, bids[], asks[]}` matching the Polymarket/Kalshi shape. WebSocket-driven once live. |
| `prediction:fincept:price:<asset_id>` | `FinceptInternalAdapter` (planned) | 5 s | 1 s | Last-trade price scalar. Same shape as `prediction:polymarket:price:*`. |

## F&O / Options (Phase 11 — Sensibull-style tab)

The F&O screen owns its own producer family. `OptionChainService` is the sole hub registrant for `option:*` and the derived `fno:pcr:*` / `fno:max_pain:*` topics. Phase 1 shipped polled REST refresh; **Phase 3** added Greeks/IV (computed in-process by `chain_math::price` → `services/options/OptionPricing`), ATM IV publishing, per-leg `option:tick:*` fan-out, and the `OISnapshotter` history producer. When the broker account has a live feed and the market is open, the strikes around the money follow its ticks between two fetches.

### Chain & per-leg streams

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `option:chain:<broker>:<underlying>:<expiry>` | `OptionChainService` | 10 s in trading hours | 5 s | Each publish says how long it stays good: a fetched chain 10 s, or three times what the fetch took if that is longer; closed market until it opens, at most 30 min; Databento 5 min; a chain kept up by live ticks at most 12 s. A chain an algo deployment depends on: 15 s / 15 s, refresh timeout 30 s. Else refresh timeout 90 s. Coalesce 250 ms. `pause_when_inactive=true`. Payload: `OptionChain` (rows[] sorted by strike asc, spot, ATM, PCR, max_pain, total OI). Producer batches CE+PE+underlying quotes via `IBroker::get_quotes` then assembles. Chain refresh runs on a worker thread to avoid blocking the UI. Right after the initial publish the producer solves IV + Greeks in-process (~0.4 ms for 600 legs) and republishes the chain with them populated; the hub coalesce window typically collapses the two publishes into one delivery. |
| `option:term:<broker>:<underlying>` | `OptionChainService` | 60 s in trading hours | 30 s | Volatility by expiry, for the Volatility sub-tab. Payload: `VolatilityTerm` (spot, time of the quotes, per expiry its date, days left, the strike nearest to the spot and the mean volatility of its call and put; the next 10 expiries). Two `IBroker::get_quotes` calls: the underlying, then all pairs. A closed market: until it opens, at most 30 min. Indian brokers only. `pause_when_inactive=true`. |
| `option:tick:<broker>:<token>` | `OptionChainService` | push-only | — | Per-leg `BrokerQuote`: every leg of a fetched chain, and every live tick of a streamed one. Coalesce 100 ms. Useful for strategy panels watching one or two legs without subscribing to the full chain. |
| `option:atm_iv:<broker>:<underlying>` | `OptionChainService` | 5 s (push-only) | — | ATM implied volatility scalar (decimal, 0.142 = 14.2%). Recomputed and republished as a side effect of every chain Greeks enrichment. Value = avg(ATM CE IV, ATM PE IV) when both are present, else whichever side is. |

### Derived analytics

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `fno:pcr:<broker>:<underlying>:<expiry>` | `OptionChainService` | push-only | — | Put/Call Ratio = sum(PE OI) / sum(CE OI). Republished on every chain publish (coalesce 250 ms). Payload: `double`. |
| `fno:max_pain:<broker>:<underlying>:<expiry>` | `OptionChainService` | push-only | — | Strike minimising total option-writer pain at expiry. Published like the ratio above. Payload: `double`. |
| `fno:fii_dii:daily` | `FiiDiiService` | 1 h | 30 min | Daily institutional flows from NSE itself (`api/fiidiiTradeReact`: buy, sell and net of its last session), which publishes them once per trading day after 6 PM IST. Payload: `QVector<FiiDiiDay>` ascending by date — the last 30 days stored in the `fii_dii_daily` SQLite table. Days on which the terminal did not ask are missing: `fii_dii_sum()` (`FiiDiiMath.h`) adds days up and names the missing ones. |
| `oi:history:<broker>:<token>:<window>` | `OISnapshotter` | 60 s | 30 s | Intraday OI series for the OI Analytics sub-tab. `<window>` = `1d` (the session on screen, from its opening: today's, or the last one while the market is closed) / `5d` / `7d`. Snapshotter subscribes to `option:chain:*`, buffers the latest CE/PE quote per token, and flushes minute-aligned rows to SQLite (`oi_snapshots`, schema v025) every 60 s. Payload: `QVector<OISample>` ordered ascending by `ts_minute`. Retention 7 days rolling — older rows are pruned hourly. |

> **Greeks:** computed in C++ per leg, from the same quotes, spot and moment as the rest of the chain (`chain_math::price`) — IV from the mid (else LTP) via `pricing::bsm_implied_vol` (Black-Scholes-Merton, q = 0, t = time to the end of trading on the expiry day, 15:30 IST or 16:00 New York, actual/365 in fractions of a day), then `pricing::bsm_greeks` at that IV. Vega per 1.00 σ, rho per 1.00 r, theta per calendar day (py_vollib's conventions; verified against py_vollib to ≤1e-12 IV error). A leg is invalid when price/S/K ≤ 0, the price is outside the no-arbitrage bounds, or IV ∉ (0, 5]. Risk-free rate `r` is read once per session from `settings.fno.risk_free_rate` (default 0.067, RBI 91-day T-bill ballpark; US chains use 0.043).

> **IV percentile pill:** every ATM IV publish UPSERTs `(underlying, expiry, today)` with the days left into the `iv_history_expiry` SQLite table (schema v073; it replaces `iv_history_daily`, which mixed expiries). The FnoHeaderBar ranks the current IV against the earlier days on which an expiry with a comparable time left was recorded (`IvPercentile.h`). No new hub topic — this is a repo-only feature. Pill displays "—" until there are 30 such days.

> **Underlying spot:** the chain producer always re-fetches the underlying quote alongside the option quotes in the same `get_quotes` batch, so subscribers don't need to cross-subscribe to `market:quote:<sym>`. Index symbols use `NSE_INDEX:<NAME>` (NIFTY/BANKNIFTY/FINNIFTY/MIDCPNIFTY) or `BSE_INDEX:<NAME>` (SENSEX/BANKEX); stocks use `NSE:<SYM>`.

> **Broker requirement:** F&O topics require a connected, instruments-loaded broker. The producer publishes `publish_error("no instruments cached for …")` when the InstrumentService cache is empty; consumers should surface a "connect a broker" prompt when this happens.

## System health

| Pattern | Producer | TTL | Min interval | Notes |
|---|---|---|---|---|
| `system:health` | `ConnectivityService` | 2 min (30 s after a failed probe) | 20 s | A longer pause the server asks for (`X-Poll-Interval`) applies instead. `GET <api_base_url>/health` latency probe. Payload `QJsonObject{ok, latency_ms, http_status, error, checked_at_ms, endpoint}`; a failure is published as a value (`ok=false`), not via `publish_error`. Refresh timeout 10 s. Registered lazily by `DashboardStatusBar` and the `ConnectionHealthWidget`. |

## Force refresh

`DataHub::request(topic, force=true)` bypasses `min_interval_ms` (so user-driven refresh buttons work inside the interval gate). Per-producer `max_requests_per_sec()` is still honoured — rage-clicking cannot hammer upstream.
