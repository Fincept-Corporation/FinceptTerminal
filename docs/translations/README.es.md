# Fincept Terminal: alternativa a Bloomberg Terminal, gratis y de código abierto

**Fincept Terminal** es un terminal financiero gratuito y de código abierto para Windows, macOS y Linux. Una sola aplicación de escritorio reúne análisis de acciones, investigación con IA, backtesting, paper trading y trading real, valoración de opciones, riesgo de cartera y datos económicos.

[**Descargar**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Guía de instalación](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Panel principal de Fincept Terminal, un software de trading gratis](../../images/Dashboard.png)

## Qué puedes hacer

| Tarea | Qué incluye | Guía |
|---|---|---|
| Análisis de acciones | Cuentas de las empresas, valoración DCF, screener de acciones gratis, gráficos, noticias | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| Análisis de acciones con IA | 37 agentes de IA, chat, tu propia clave de LLM o un modelo local con Ollama | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| Trading algorítmico | Creador de estrategias sin código, escáneres, API de brókeres | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting y paper trading | Cinco motores, prueba walk-forward, Monte Carlo, cuenta virtual | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Opciones y cartera | Valoración de opciones, griegas, superficie de volatilidad, VaR, optimización de carteras | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| Cripto | 14 exchanges, libro de órdenes, Polymarket y Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| Datos de mercado y económicos | 204 conectores, 145 sin clave de API | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | Servidor MCP integrado, en tu propio ordenador | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>Las guías están en inglés.</sub>

El paper trading es trading simulado con dinero virtual. El trading real usa tu dinero a través de tu propio bróker.

## Para la Bolsa de Madrid y las acciones de EE. UU.

- En la Bolsa de Madrid los símbolos acaban en `.MC`, por ejemplo `ITX.MC`. Las acciones de EE. UU. van sin sufijo.
- Datos del BCE, Eurostat, datos.gob.es y el Banco Interamericano de Desarrollo.
- Brókeres: Interactive Brokers, Saxo Bank y MetaTrader 4/5. No hay una conexión de bróker hecha especialmente para la Bolsa de Madrid.

## Instalación

| Sistema | Archivo |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| Otras distribuciones de Linux | Flatpak |

Todos los archivos están en la [página de releases](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). La primera vez creas una cuenta gratuita de Fincept e inicias sesión; después la aplicación instala su propio Python. Si eres desarrollador, [GETTING_STARTED.md](../GETTING_STARTED.md) explica cómo compilar desde el código.

## ¿Código abierto o Enterprise?

Este repositorio es la edición gratuita AGPL-3.0 para aprendizaje, uso personal e investigación académica, con una versión al mes. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) es la edición privada para empresas y profesionales, con datos propios, créditos de IA y soporte prioritario. [Precios actuales](https://finceptterminal.ai/pricing).

## Preguntas frecuentes

**¿Fincept Terminal es gratis?**
Sí. Solo pagas los servicios de datos o de IA que decidas conectar.

**¿Es un Bloomberg Terminal de verdad?**
No. Es un proyecto independiente. No tiene los datos ni el chat de Bloomberg, pero cubre investigación, análisis y trading.

**¿Necesito saber programar?**
No. Si sabes Python, puedes añadir tus propios scripts.

**¿Sirve para hacer trading con IA y trading algorítmico con Python?**
Incluye 37 agentes de IA y un creador de estrategias sin código. Con Python puedes añadir tus propios scripts y probar ideas con backtesting gratis.

## De dónde vienen los datos

**Fincept es dueña del código de este repositorio, no de los datos de mercado que ves con él.** El terminal es software que se ejecuta en tu ordenador. Fincept no suministra, vende ni revende datos de precios bursátiles a través de él.

- **Los precios vienen de tus propias fuentes.** Cotizaciones, gráficos, libros de órdenes y cadenas de opciones —de NSE, BSE o cualquier otra bolsa— los obtiene el terminal en tu equipo, directamente de la fuente que elijas: tu cuenta de bróker, el feed público de una bolsa o un proveedor como Yahoo Finance, con tu propio inicio de sesión o clave de API.
- **Cada fuente pone las reglas de sus datos.** Las bolsas y los brókeres suelen permitir sus datos solo para uso propio. Mostrarlos públicamente o pasarlos a terceros normalmente requiere una licencia de la bolsa (en el caso de NSE, de NSE Data & Analytics). Las API de brókeres como Kite Connect son para uso personal.
- **Las funciones de la cuenta Fincept** —inicio de sesión, IA con créditos de Fincept y, si la activas, la sincronización de tus propias listas de seguimiento y carteras— usan los servidores de Fincept.

## Licencia

**AGPL-3.0-or-later** — texto completo en [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE).

Gratis para uso personal, aprendizaje e investigación académica. AGPL-3.0 es **copyleft fuerte, no permisiva**: si distribuyes una compilación modificada, o la ejecutas como servicio al que acceden otras personas, debes publicar tus cambios bajo la misma licencia. Para la mayoría de los departamentos legales, ahí se acaba la discusión — y por eso las firmas eligen **[Enterprise](https://finceptterminal.ai/enterprise)**, que es propietaria y no arrastra obligaciones de copyleft. El uso personal, sin distribución, no conlleva ninguna obligación.

Fincept ya no vende una licencia comercial o académica aparte para este repositorio. Las necesidades comerciales, empresariales y universitarias se cubren con **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)**.

**Marcas.** «Fincept», «Fincept Terminal» y el logotipo de Fincept son marcas de Fincept Corporation. Su uso en cualquier producto bifurcado, derivado, renombrado o comercial requiere autorización previa por escrito.

<sub>Bloomberg y Bloomberg Terminal son marcas de Bloomberg Finance L.P. Fincept no está afiliada a Bloomberg. Nada de esto es asesoramiento de inversión. · Original en inglés: [README.md](../../README.md)</sub>
