# Fincept Terminal: Bloomberg Terminal Alternative, kostenlos und Open Source

**Fincept Terminal** ist ein kostenloses, quelloffenes Finanzterminal für Windows, macOS und Linux. Eine Desktop-App für Aktienanalyse, KI-Research, Backtesting, Paper- und Live-Trading, Optionsbewertung, Portfoliorisiko und Wirtschaftsdaten.

[**Herunterladen**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Installationsanleitung](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Dashboard von Fincept Terminal, einer Börsensoftware für Windows, Mac und Linux](../../images/Dashboard.png)

## Was Sie damit machen können

| Aufgabe | Enthalten | Anleitung |
|---|---|---|
| Aktienanalyse | Unternehmenszahlen, DCF-Bewertung, Aktien Screener, Charts, News | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| KI Aktienanalyse | 37 KI-Agenten, Chat, eigener LLM-Schlüssel oder ein lokales Modell über Ollama | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| Algorithmischer Handel | Strategie-Baukasten ohne Code, Scanner, Broker-APIs | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting und Paper-Trading | Fünf Engines, Walk-Forward-Test, Monte-Carlo, virtuelles Konto | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Optionen und Portfolio | Optionsbewertung, Griechen, Volatilitätsfläche, VaR, Portfoliooptimierung | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| Krypto | 14 Börsen, Orderbuch, Polymarket und Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| Markt- und Wirtschaftsdaten | 204 Konnektoren, 145 davon ohne API-Schlüssel | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | Eingebauter MCP-Server auf Ihrem eigenen Rechner | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>Die Anleitungen sind auf Englisch.</sub>

Paper-Trading ist simulierter Handel mit virtuellem Geld. Live-Trading ist Handel mit echtem Geld über Ihren eigenen Broker.

## Für die Börsen in Deutschland und der Schweiz

- Xetra-Symbole enden auf `.DE`, zum Beispiel `SAP.DE`. Titel der SIX Swiss Exchange enden auf `.SW`, zum Beispiel `NESN.SW`.
- Wirtschaftsdaten kommen unter anderem von der EZB, Eurostat, GovData und der Schweizerischen Nationalbank.
- Als Broker lassen sich Interactive Brokers, Saxo Bank und MetaTrader 4/5 anbinden.

## Installation

| System | Datei |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| Andere Linux-Distributionen | Flatpak |

Alle Dateien finden Sie auf der [Releases-Seite](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). Beim ersten Start legen Sie ein kostenloses Fincept-Konto an und melden sich an. Danach installiert die App ihr eigenes Python. Entwickler bauen die App nach [GETTING_STARTED.md](../GETTING_STARTED.md) aus dem Quellcode.

## Open Source oder Enterprise?

Dieses Repository enthält die kostenlose AGPL-3.0-Edition für Lernzwecke, private Nutzung und akademische Forschung, mit einem Release pro Monat. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) ist die private Edition für Firmen und Profis, mit eigenen Daten, KI-Credits und priorisiertem Support. [Aktuelle Preise](https://finceptterminal.ai/pricing).

## Häufige Fragen

**Gibt es eine kostenlose Bloomberg Terminal Alternative?**
Ja. Fincept Terminal ist kostenlos. Sie zahlen nur für Daten- oder KI-Dienste, die Sie selbst anbinden.

**Ist das ein echtes Bloomberg Terminal?**
Nein. Es ist ein unabhängiges Projekt. Es hat keine Bloomberg-Daten und keinen Bloomberg-Chat, deckt aber Research, Analyse und Handel ab.

**Muss ich programmieren können?**
Nein. Wenn Sie Python können, ergänzen Sie eigene Skripte.

**Kann ich Fincept Terminal als Aktienanalyse Software kostenlos auf Mac oder Linux nutzen?**
Ja. Die Desktop-App gibt es für Windows, macOS (Apple Silicon) und Linux.

## Woher die Daten stammen

**Fincept besitzt den Code in diesem Repository — nicht die Marktdaten, die Sie damit ansehen.** Das Terminal ist Software, die auf Ihrem Computer läuft. Fincept liefert, verkauft oder vertreibt darüber keine Börsenkursdaten.

- **Kurse stammen aus Ihren eigenen Quellen.** Kurse, Charts, Orderbücher und Optionsketten — für NSE, BSE oder jede andere Börse — ruft das Terminal auf Ihrem Rechner direkt bei der Quelle Ihrer Wahl ab: Ihrem Brokerkonto, dem öffentlichen Feed einer Börse oder einem Anbieter wie Yahoo Finance, mit Ihrem eigenen Login oder API-Schlüssel.
- **Für die Daten jeder Quelle gelten deren Regeln.** Börsen und Broker erlauben ihre Daten meist nur für den eigenen Gebrauch. Wer sie öffentlich zeigt oder an andere weitergibt, braucht in der Regel eine Lizenz der Börse (bei der NSE von NSE Data & Analytics). Broker-APIs wie Kite Connect sind für die persönliche Nutzung gedacht.
- **Funktionen des Fincept-Kontos** — Anmeldung, KI mit Fincept-Credits und, falls aktiviert, die Synchronisierung Ihrer eigenen Watchlists und Portfolios — nutzen die Server von Fincept.

## Lizenz

**AGPL-3.0-or-later** — vollständiger Text in [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE).

Kostenlos für private Nutzung, Lernzwecke und akademische Forschung. AGPL-3.0 ist **starkes Copyleft, nicht permissiv**: Wer einen modifizierten Build verbreitet oder als Dienst betreibt, den andere erreichen, muss seine Änderungen unter derselben Lizenz veröffentlichen. Für die meisten Rechtsabteilungen endet die Diskussion genau hier — und deshalb nehmen Firmen **[Enterprise](https://finceptterminal.ai/enterprise)**, das proprietär ist und keine Copyleft-Pflichten mit sich bringt. Private, nicht verbreitete Nutzung bringt keinerlei Pflichten mit sich.

Fincept verkauft für dieses Repository keine separate kommerzielle oder akademische Lizenz mehr. Kommerzieller, unternehmerischer und universitärer Bedarf wird über **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** abgedeckt.

**Marken.** „Fincept", „Fincept Terminal" und das Fincept-Logo sind Marken der Fincept Corporation. Die Verwendung in geforkten, abgeleiteten, umbenannten oder kommerziellen Produkten bedarf der vorherigen schriftlichen Genehmigung.

<sub>Bloomberg und Bloomberg Terminal sind Marken von Bloomberg Finance L.P. Fincept steht in keiner Verbindung zu Bloomberg. Nichts hier ist eine Anlageberatung. · Englisches Original: [README.md](../../README.md)</sub>
