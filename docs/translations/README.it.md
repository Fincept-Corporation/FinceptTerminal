# Fincept Terminal: l'alternativa a Bloomberg Terminal gratuita e open source

**Fincept Terminal** è un terminale finanziario gratuito e open source per Windows, macOS e Linux. Un'unica applicazione desktop per l'analisi delle azioni, la ricerca con l'IA, il backtesting, il paper trading e il trading reale, la valutazione delle opzioni, il rischio di portafoglio e i dati economici.

[**Scarica**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Guida all'installazione](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Dashboard di Fincept Terminal, software analisi azioni](../../images/Dashboard.png)

## Cosa puoi fare

| Attività | Cosa include | Guida |
|---|---|---|
| Analisi delle azioni | Bilanci delle società, valutazione DCF, screener azioni, grafici, notizie | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| Analisi delle azioni con l'IA | 37 agenti IA, chat, la tua chiave LLM o un modello locale con Ollama | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| Trading algoritmico | Creazione di strategie senza codice, scanner, API dei broker | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting e paper trading | Cinque motori, test walk-forward, Monte Carlo, conto virtuale | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Opzioni e portafoglio | Valutazione delle opzioni, greche, superficie di volatilità, VaR, ottimizzazione di portafoglio | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| Cripto | 14 exchange, book degli ordini, Polymarket e Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| Dati di mercato ed economici | 204 connettori, 145 senza chiave API | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | Server MCP integrato, sul tuo computer | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>Le guide sono in inglese.</sub>

Il paper trading è trading simulato con denaro virtuale. Il trading reale usa denaro vero, tramite il tuo broker.

## Per Borsa Italiana

- I simboli di Borsa Italiana (Milano) terminano in `.MI`, per esempio `ENEL.MI`.
- Dati economici da BCE ed Eurostat.
- Broker: Interactive Brokers, Saxo Bank e MetaTrader 4/5.

## Installazione

| Sistema | File |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| Altre distribuzioni Linux | Flatpak |

Tutti i file sono nella [pagina delle release](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). Al primo avvio crei un account Fincept gratuito e accedi; poi l'app installa il proprio Python. Per gli sviluppatori: [GETTING_STARTED.md](../GETTING_STARTED.md) spiega come compilare dal codice sorgente.

## Open source o Enterprise?

Questo repository è l'edizione gratuita AGPL-3.0 per lo studio, l'uso personale e la ricerca accademica, con una release al mese. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) è l'edizione privata per aziende e professionisti, con dati propri, crediti IA e assistenza prioritaria. [Prezzi aggiornati](https://finceptterminal.ai/pricing).

## Domande frequenti

**Fincept Terminal è gratis?**
Sì. Paghi solo i servizi di dati o di IA che decidi di collegare.

**È un vero Bloomberg Terminal?**
No. È un progetto indipendente. Non ha i dati né la chat di Bloomberg, ma copre ricerca, analisi e trading.

**Devo saper programmare?**
No. Se conosci Python, puoi aggiungere i tuoi script.

**Esiste un software trading gratis per provare senza rischiare denaro?**
Sì. Con Fincept Terminal puoi fare paper trading su un conto virtuale e testare le strategie con il backtesting.

## Da dove vengono i dati

**Fincept è proprietaria del codice di questo repository, non dei dati di mercato che visualizzi con esso.** Il terminale è un software che gira sul tuo computer. Tramite il terminale, Fincept non fornisce, non vende e non rivende dati sui prezzi di borsa.

- **I prezzi vengono dalle tue fonti.** Quotazioni, grafici, book degli ordini e catene di opzioni, per NSE, BSE o qualsiasi altra borsa, sono scaricati dal terminale sulla tua macchina, direttamente dalla fonte che scegli: il tuo conto presso un broker, il feed pubblico di una borsa o un fornitore come Yahoo Finance, con le tue credenziali o la tua chiave API.
- **Ai dati di ogni fonte si applicano le regole di quella fonte.** Le borse e i broker di solito consentono l'uso dei loro dati solo per uso proprio. Mostrarli pubblicamente o trasmetterli ad altri richiede normalmente una licenza della borsa (per NSE, di NSE Data & Analytics). Le API dei broker, come Kite Connect, sono per uso personale.
- **Le funzioni dell'account Fincept** (accesso, IA con crediti Fincept e, se la attivi, la sincronizzazione delle tue watchlist e dei tuoi portafogli) usano i server di Fincept.

## Licenza

**AGPL-3.0-or-later**, testo completo in [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE).

Gratuito per uso personale, studio e ricerca accademica. AGPL-3.0 è una licenza **a copyleft forte, non permissiva**: se distribuisci una versione modificata, o la esegui come servizio accessibile ad altre persone, devi pubblicare le tue modifiche con la stessa licenza. Per la maggior parte degli uffici legali è il punto che chiude la discussione, ed è per questo che le aziende scelgono **[Enterprise](https://finceptterminal.ai/enterprise)**, che è proprietario e non comporta obblighi di copyleft da gestire. L'uso personale, senza distribuzione, non comporta alcun obbligo.

Fincept non vende più una licenza commerciale o accademica separata per questo repository. Le esigenze commerciali, aziendali e universitarie sono coperte da **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)**.

**Marchi.** "Fincept", "Fincept Terminal" e il logo Fincept sono marchi di Fincept Corporation. L'uso in qualsiasi prodotto forkato, derivato, rinominato o commerciale richiede un'autorizzazione scritta preventiva.

<sub>Bloomberg e Bloomberg Terminal sono marchi di Bloomberg Finance L.P. Fincept non è affiliata a Bloomberg. Nulla di quanto riportato qui è una consulenza di investimento. · Originale in inglese: [README.md](../../README.md)</sub>
