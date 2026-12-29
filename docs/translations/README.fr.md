# Fincept Terminal : une alternative au terminal Bloomberg, gratuite et open source

**Fincept Terminal** est un logiciel bourse gratuit pour Windows, macOS et Linux. Une seule application de bureau réunit l'analyse d'actions, la recherche par IA, le backtesting, le paper trading et le trading réel, la valorisation d'options, le risque de portefeuille et les données économiques.

[**Télécharger**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Guide d'installation](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Tableau de bord de Fincept Terminal, logiciel d'analyse boursière](../../images/Dashboard.png)

## Ce que vous pouvez faire

| Tâche | Inclus | Guide |
|---|---|---|
| Analyse d'actions | Comptes des entreprises, valorisation DCF, screener actions gratuit, graphiques, actualités | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| Analyse d'actions par IA | 37 agents IA, chat, votre propre clé LLM ou un modèle local via Ollama | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| Trading algorithmique | Créateur de stratégies sans code, scanners, API de courtiers | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting et paper trading | Cinq moteurs, test walk-forward, Monte Carlo, compte virtuel | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Options et portefeuille | Valorisation d'options, grecques, surface de volatilité, VaR, optimisation de portefeuille | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| Crypto | 14 plateformes d'échange, carnet d'ordres, Polymarket et Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| Données de marché et données économiques | 204 connecteurs, dont 145 sans clé d'API | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | Serveur MCP intégré, sur votre propre ordinateur | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>Les guides sont en anglais.</sub>

Le paper trading est un trading simulé, avec de l'argent virtuel. Le trading réel engage votre argent, via votre propre courtier.

## Pour les bourses de Paris et de Toronto

- Sur Euronext Paris, les symboles finissent par `.PA`, par exemple `MC.PA`. À Toronto, ils finissent par `.TO`, par exemple `SHOP.TO`.
- Données : BCE, Eurostat et data.gouv.fr ; pour le Canada, Statistique Canada et la Banque du Canada.
- Courtiers : Interactive Brokers, Saxo Bank et MetaTrader 4/5.

## Installation

| Système | Fichier |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| Autres distributions Linux | Flatpak |

Tous les fichiers sont sur la [page des releases](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). Au premier lancement, vous créez un compte Fincept gratuit et vous vous connectez ; l'application installe ensuite son propre Python. Développeurs : [GETTING_STARTED.md](../GETTING_STARTED.md) explique comment compiler depuis les sources.

## Open source ou Enterprise ?

Ce dépôt contient l'édition libre AGPL-3.0, pour l'apprentissage, l'usage personnel et la recherche académique, avec une version par mois. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) est l'édition privée pour les sociétés et les professionnels, avec ses propres données, des crédits IA et un support prioritaire. [Tarifs actuels](https://finceptterminal.ai/pricing).

## Questions fréquentes

**Fincept Terminal est-il gratuit ?**
Oui. Vous ne payez que les services de données ou d'IA que vous choisissez de connecter.

**Est-ce un vrai terminal Bloomberg ?**
Non. C'est un projet indépendant. Il n'a ni les données Bloomberg ni le chat Bloomberg, mais il couvre la recherche, l'analyse et le trading.

**Faut-il savoir coder ?**
Non. Si vous connaissez Python, vous pouvez ajouter vos propres scripts.

**Peut-on faire du trading algorithmique Python et du backtesting gratuit ?**
Oui. Le logiciel propose cinq moteurs de backtesting et un compte virtuel, et vous pouvez ajouter vos scripts Python. C'est un logiciel bourse open source.

## D'où viennent les données

**Fincept possède le code de ce dépôt — pas les données de marché que vous consultez avec.** Le terminal est un logiciel qui s'exécute sur votre ordinateur. Fincept n'y fournit, ne vend ni ne revend aucune donnée de cours boursiers.

- **Les cours viennent de vos propres sources.** Cotations, graphiques, carnets d'ordres et chaînes d'options — pour NSE, BSE ou toute autre bourse — sont récupérés par le terminal sur votre machine, directement auprès de la source que vous choisissez : votre compte de courtage, le flux public d'une bourse ou un fournisseur comme Yahoo Finance, avec votre propre identifiant ou clé d'API.
- **Les règles de chaque source s'appliquent à ses données.** Les bourses et les courtiers autorisent généralement leurs données pour votre usage personnel uniquement. Les afficher publiquement ou les transmettre à d'autres nécessite en principe une licence de la bourse (pour NSE, auprès de NSE Data & Analytics). Les API de courtiers comme Kite Connect sont réservées à un usage personnel.
- **Les fonctions du compte Fincept** — connexion, IA avec les crédits Fincept et, si vous l'activez, la synchronisation de vos propres listes de suivi et portefeuilles — passent par les serveurs de Fincept.

## Licence

**AGPL-3.0-or-later** — texte intégral dans [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE).

Gratuit pour l'usage personnel, l'apprentissage et la recherche académique. AGPL-3.0 est une licence **copyleft forte, non permissive** : si vous distribuez une version modifiée, ou si vous l'exploitez comme un service accessible à d'autres, vous devez publier vos modifications sous la même licence. Pour la plupart des directions juridiques, c'est la ligne qui clôt le débat — d'où le choix d'**[Enterprise](https://finceptterminal.ai/enterprise)** par les sociétés : propriétaire, sans aucune obligation de copyleft à gérer. L'usage personnel non distribué n'entraîne aucune obligation.

Fincept ne vend plus de licence commerciale ou académique distincte pour ce dépôt. Les besoins commerciaux, d'entreprise et universitaires sont couverts par **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)**.

**Marques.** « Fincept », « Fincept Terminal » et le logo Fincept sont des marques de Fincept Corporation. Leur usage dans tout produit forké, dérivé, renommé ou commercial requiert une autorisation écrite préalable.

<sub>Bloomberg et Bloomberg Terminal sont des marques de Bloomberg Finance L.P. Fincept n'est pas affiliée à Bloomberg. Rien ici ne constitue un conseil en investissement. · Version originale anglaise : [README.md](../../README.md)</sub>
