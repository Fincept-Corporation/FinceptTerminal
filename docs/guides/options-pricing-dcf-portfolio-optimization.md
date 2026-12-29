# Options pricing, DCF model and portfolio optimization software

Fincept Terminal puts the main tools of quantitative finance in one free desktop app: an options pricing calculator, a volatility surface viewer, a DCF model, portfolio optimization and a QuantLib suite.

![3D implied volatility surface](../../images/SurfaceAnalytics.png)

## Options pricing calculator

| | Included |
|---|---|
| **Models** | Black-Scholes-Merton, binomial tree (CRR), Barone-Adesi-Whaley, Black-76, Bachelier |
| **Payoffs** | Vanilla, digital, barrier, Asian and spread options |
| **Greeks** | Up to third order, also in dollars for a position |
| **Other instruments** | Bonds, FX options, interest rate swaps, credit default swaps |

The calculations run on your computer in C++. You can load the spot price, dividend yield and implied volatility from the market.

## Volatility surface and 34 more

Surface Analytics draws 35 surface types in 3D: implied and local volatility, skew, Greeks, yield curves, swaptions, FX volatility, credit spreads, commodity forwards, correlation, VaR and stress tests. Some need a data key or a CSV file of your own.

## DCF valuation and quality scores

- **DCF model** with WACC, growth stages and a sensitivity table
- **Reverse DCF:** the growth rate that today's price already assumes
- **Altman Z-score, Piotroski F-score and Beneish M-score**
- **M&A models:** LBO, accretion and dilution, trading comparables

## Portfolio optimization and risk

- Portfolio optimization and efficient frontier
- VaR, drawdown, Sharpe ratio and correlation
- Stress tests, what-if trades, tax lots and QuantStats reports

## QuantLib suite

Eighteen modules cover curves, instruments, pricing, volatility, stochastic models, risk and regulation. The suite runs through your free Fincept account; some functions use credits or the Pro plan. Everything else on this page runs without them.

## For Python users

The same analytics are available as scripts: [statsmodels](../../fincept-qt/scripts/Analytics/statsmodels_wrapper/README.md), [PyPortfolioOpt](../../fincept-qt/scripts/Analytics/pyportfolioopt_wrapper/README.md), [py_vollib](../../fincept-qt/scripts/Analytics/py_vollib_wrapper/README.md) and [more](../../fincept-qt/scripts/Analytics/README.md).

## Questions

**Can I use this instead of an Excel DCF template?** Yes. It loads the financial statements for you, and every assumption can be changed.

**Which options model should I use?** Black-Scholes-Merton for European options; a binomial tree or Barone-Adesi-Whaley for American ones.

[Back to Fincept Terminal](../../README.md) · [Backtesting](backtesting-paper-trading-software.md) · [Stock market data](free-stock-market-data-api-python.md)
