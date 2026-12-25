> [!IMPORTANT]
> ## 🔒 Fincept Terminal **Enterprise** — la edición privada ya está disponible.
> Datos en tiempo real · Investigación con IA multiagente · Ejecución con bróker, backtest y algos en vivo · Soporte prioritario ·
> Análisis de renta variable · Gestión de carteras · Flujos de trabajo financieros · Quant Research Lab · Marítimo · Geopolítica
>
> | Plan | Precio |
> |:--|:--:|
> | **Exclusive** | **15 $** /usuario/mes |
> | **Exclusive+** | **30 $** /usuario/mes |
> | **Exclusive Pro** ⭐ El más popular | **45 $** /usuario/mes |
>
> [![Obtener Enterprise →](https://img.shields.io/badge/Obtener_Enterprise_%E2%86%92-C06524?style=for-the-badge)](https://finceptterminal.ai/enterprise/signup) &nbsp; [![Comparar planes](https://img.shields.io/badge/Comparar_planes-1F2328?style=for-the-badge)](https://finceptterminal.ai/pricing)
>
> <sub>Sin permanencia anual, cancela cuando quieras · Este repositorio de código abierto sigue siendo gratuito bajo AGPL-3.0</sub>

# Fincept Terminal

<div align="center">

[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-C06524)](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](https://isocpp.org/)
[![Qt6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt&logoColor=white)](https://www.qt.io/)
[![Python](https://img.shields.io/badge/Python-3.11+-3776AB?logo=python&logoColor=white)](https://www.python.org/)

### **Tu pensamiento es el único límite. Los datos no lo son.**

Plataforma de inteligencia financiera de última generación, con analítica de nivel institucional, automatización con IA y conectividad de datos sin límites.

[📥 Descargar](https://github.com/Fincept-Corporation/FinceptTerminal/releases) · [🏢 Enterprise](https://finceptterminal.ai/enterprise) · [💳 Precios](https://finceptterminal.ai/pricing) · [📖 Manual](https://finceptterminal.ai/manual) · [💬 Discord](https://discord.gg/ae87a8ygbN)

https://github.com/user-attachments/assets/f8fbabf2-400b-4d66-9e9c-565c8bda5a50

</div>

---

## Acerca de

**Fincept Terminal** es un terminal de escritorio nativo en C++20 para investigación financiera — interfaz Qt6, analítica con Python 3.11 embebido, un solo binario, sin Electron. Es un proyecto de investigación de código abierto y una alternativa gratuita a los terminales financieros cerrados y de pago.

Dos ediciones funcionan sobre un mismo núcleo de datos. **[Enterprise](https://finceptterminal.ai/enterprise)** es la versión privada y de código cerrado en la que el equipo trabaja a diario, para fondos, family offices y mesas de análisis. **Este repositorio** es la edición libre AGPL-3.0 — aprendizaje, uso personal, investigación académica — con una versión al mes.

Usa la edición abierta si eres estudiante, aficionado o académico. Usa Enterprise si eres una firma, o si el terminal es tu medio de vida: el copyleft de AGPL no aplica, y el coste real de la edición abierta son tus propias facturas de datos y de LLM, cobradas por token y sin techo.

| | Código abierto | **Enterprise** |
|---|---|---|
| **Licencia** | AGPL-3.0 — copyleft fuerte | Propietaria — sin obligaciones de copyleft |
| **Coste** | Gratis, más tus facturas de datos y LLM | **15 $ / 30 $ / 45 $** por usuario/mes |
| **Datos** | Se obtienen en tu equipo, desde tus propias fuentes y claves | Conjuntos de datos privados, más histórico, point-in-time |
| **IA** | Tu propia clave de LLM | 400–5.000 créditos incluidos · investigación multiagente · sala de datos privada |
| **Trading** | Papel + trading en vivo con tu bróker | Enrutamiento en vivo gestionado, analítica de ejecución, SLA prioritario |
| **Controles** | — | SSO/SAML, registros de auditoría, RBAC, soporte con SLA |

[**Ver Enterprise →**](https://finceptterminal.ai/enterprise) · [Comparativa completa](https://finceptterminal.ai/comparison) · [Precios](https://finceptterminal.ai/pricing) · [FAQ](https://finceptterminal.ai/faq)

---

## Enterprise

41 módulos repartidos en seis mesas — investigación agéntica, quant lab y backtesting, análisis fundamental profundo, mercados y ejecución, macro e inteligencia global, y tu propio espacio de trabajo. Todo ello en un [manual de 700 páginas](https://finceptterminal.ai/manual).

| | **Exclusive** | **Exclusive+** | **Exclusive Pro** ★ |
|---|---|---|---|
| | **15 $**/usuario/mes | **30 $**/usuario/mes | **45 $**/usuario/mes |
| Créditos de IA / mes | 400 | 2.000 | 5.000 |
| Deep research + equipos de agentes | — | ✓ | ✓ |
| Trading en vivo + algos | — | — | ✓ |

Facturación mensual, sin permanencia anual, sin mínimo de licencias — **180–540 $ por usuario y año**, frente a unos 27.000 $ de una licencia Bloomberg. Las condiciones trimestrales y para universidades están en la [página de precios](https://finceptterminal.ai/pricing). No hay precios negociados ni licencia comercial aparte.

Enterprise necesita su propia cuenta — las cuentas gratuitas de Fincept no sirven para entrar.

[**Crear cuenta**](https://finceptterminal.ai/enterprise/signup) · [**Reservar una demo**](https://calendly.com/nikultilak/fincept-terminal-demo)

---

## Instalación

Los instaladores para **Windows x64**, **Linux x64** (`.run` / `.deb` / `.rpm`) y **macOS (Apple silicon)** están en la [página de releases](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest).

**Compilar desde el código** — Linux/macOS: `git clone … && ./setup.sh`. Windows, compilaciones manuales, el conjunto de herramientas fijado (**CMake 3.27.7 · Ninja 1.11.1 · Qt 6.8.3 · Python 3.11.9**) y la resolución de problemas están en **[docs/GETTING_STARTED.md](../GETTING_STARTED.md)**. Las versiones están fijadas — otras no están soportadas.

> ¿Buscas la compilación Enterprise? Tiene sus propios instaladores firmados para Windows, macOS y Linux, detrás de un inicio de sesión Enterprise — [consíguelos aquí](https://finceptterminal.ai/enterprise).

---

## Qué incluye la edición abierta

- **Analítica** — DCF, optimización de carteras, VaR/Sharpe, valoración de derivados, renta fija, alternativos, más una suite QuantLib de 18 módulos
- **IA** — 37 agentes de trader/inversor, economía y geopolítica; con tu propia clave (OpenAI, Anthropic, Gemini, Groq, DeepSeek, OpenRouter, Ollama)
- **Datos** — más de 100 conectores: FRED, FMI, Banco Mundial, DBnomics, AkShare, Polygon, Kraken, Yahoo Finance, APIs gubernamentales
- **Trading** — feeds de cripto y renta variable, motor de paper trading, 16 integraciones de bróker
- **Automatización** — editor de nodos visual, herramientas MCP, AI Quant Lab (ML, descubrimiento de factores, RL)
- **Inteligencia global** — seguimiento marítimo, análisis geopolítico, mapa de relaciones

C++20 nativo · Qt6 · Python 3.11 embebido · un solo binario · sin Node.js ni navegador.

---

## De dónde vienen los datos

**Fincept es dueña del código de este repositorio, no de los datos de mercado que ves con él.** El terminal es software que se ejecuta en tu ordenador. Fincept no suministra, vende ni revende datos de precios bursátiles a través de él.

- **Los precios vienen de tus propias fuentes.** Cotizaciones, gráficos, libros de órdenes y cadenas de opciones —de NSE, BSE o cualquier otra bolsa— los obtiene el terminal en tu equipo, directamente de la fuente que elijas: tu cuenta de bróker, el feed público de una bolsa o un proveedor como Yahoo Finance, con tu propio inicio de sesión o clave de API.
- **Cada fuente pone las reglas de sus datos.** Las bolsas y los brókeres suelen permitir sus datos solo para uso propio. Mostrarlos públicamente o pasarlos a terceros normalmente requiere una licencia de la bolsa (en el caso de NSE, de NSE Data & Analytics). Las API de brókeres como Kite Connect son para uso personal.
- **Las funciones de la cuenta Fincept** —inicio de sesión, IA con créditos de Fincept y, si la activas, la sincronización de tus propias listas de seguimiento y carteras— usan los servidores de Fincept.

---

## Cómo se mantiene este repositorio

Este repositorio **sigue siendo público y no se va a eliminar**. Todo lo ya publicado permanece publicado.

Ahora publica **una versión al mes** en lugar de desarrollo continuo, porque el trabajo diario del equipo está en Enterprise. Las issues y los pull requests se siguen revisando, y las correcciones llegan en el ciclo mensual. Los informes de seguridad, a [support@fincept.in](mailto:support@fincept.in).

---

## Contribuir

Nuevos conectores de datos, agentes de IA, módulos de analítica, pantallas C++ y documentación: todo es bienvenido.

[Guía de contribución](../CONTRIBUTING.md) · [Guía C++](../CPP_CONTRIBUTOR_GUIDE.md) · [Guía Python](../PYTHON_CONTRIBUTOR_GUIDE.md) · [Arquitectura](../ARCHITECTURE.md) · [Reportar un fallo](https://github.com/Fincept-Corporation/FinceptTerminal/issues) · [Proponer una función](https://github.com/Fincept-Corporation/FinceptTerminal/discussions)

---

## También de Fincept

- **[Fincept Data API](https://docs.fincept.in)** — más de 500 endpoints REST, más de 423.000 instrumentos, más de 2.000 fuentes. Capa gratuita incluida con cualquier cuenta.
- **[Quantcept](https://quantcept.io)** — mesa de investigación con IA para mercados: datos primarios, backtests, carteras, documentos y monitores 24/7. Empieza gratis; Alpha 14 $ / Apex 24 $ por 30 días.

---

## Licencia

**AGPL-3.0-or-later** — texto completo en [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE).

Gratis para uso personal, aprendizaje e investigación académica. AGPL-3.0 es **copyleft fuerte, no permisiva**: si distribuyes una compilación modificada, o la ejecutas como servicio al que acceden otras personas, debes publicar tus cambios bajo la misma licencia. Para la mayoría de los departamentos legales, ahí se acaba la discusión — y por eso las firmas eligen **[Enterprise](https://finceptterminal.ai/enterprise)**, que es propietaria y no arrastra obligaciones de copyleft. El uso personal, sin distribución, no conlleva ninguna obligación.

Fincept ya no vende una licencia comercial o académica aparte para este repositorio. Las necesidades comerciales, empresariales y universitarias se cubren con **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** a los precios publicados arriba.

**Marcas.** «Fincept», «Fincept Terminal» y el logotipo de Fincept son marcas de Fincept Corporation. Su uso en cualquier producto bifurcado, derivado, renombrado o comercial requiere autorización previa por escrito.

Consultas: [support@fincept.in](mailto:support@fincept.in) · [Términos](https://finceptterminal.ai/terms) · [Privacidad](https://finceptterminal.ai/privacy)

© 2025–2026 Fincept Corporation. Todos los derechos reservados.

---

<div align="center">

### **Tu pensamiento es el único límite. Los datos no lo son.**

⭐ **Estrella** · 🔄 **Comparte** · 🤝 **Contribuye**

<sub>Original en inglés: <a href="../../README.md">README.md</a></sub>

</div>
