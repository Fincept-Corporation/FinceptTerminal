"""Trading Comparables Analysis - Public Company Comps

Every amount of a company (market cap, enterprise value, revenue, EBITDA, ...) is in the currency its share trades in
(pounds, not pence); statements in another currency are converted at today's rate. Enterprise value = market cap +
debt + preferred stock + minority interest - cash. A figure Yahoo Finance does not have is None, never 0.
"""
import math
import sys
from pathlib import Path
from typing import Dict, Any, List, Optional
import numpy as np
from dataclasses import asdict, dataclass
from statistics import median, mean, stdev
from datetime import datetime

scripts_path = Path(__file__).parent.parent.parent.parent
sys.path.append(str(scripts_path))

try:
    import yfinance  # noqa: F401 - fincept_yahoo works through it
    import fincept_yahoo as fy
except ImportError:
    fy = None

try:
    import fincept_json
except ImportError:  # pragma: no cover - run from an unusual folder
    fincept_json = None


def _num(value) -> Optional[float]:
    try:
        v = float(value)
    except (TypeError, ValueError):
        return None
    return v if math.isfinite(v) else None


def _ratio(amount, base) -> Optional[float]:
    """amount / base; None when either is unknown or the base is not positive (such a multiple says nothing)."""
    return amount / base if amount is not None and base is not None and base > 0 else None


def _quiet_stdout():
    """yfinance (and the per-ticker error line below) print; stdout carries exactly one JSON reply."""
    if fincept_json is not None:
        return fincept_json.stdout_to_stderr()
    import contextlib
    return contextlib.redirect_stdout(sys.stderr)  # pragma: no cover

@dataclass
class TradingComp:
    ticker: str
    company_name: str
    currency: str  # of every amount below
    market_cap: float
    enterprise_value: Optional[float]
    revenue_ltm: Optional[float]
    ebitda_ltm: Optional[float]
    ebit_ltm: Optional[float]
    net_income_ltm: Optional[float]
    total_debt: Optional[float]
    cash: Optional[float]
    shares_outstanding: Optional[float]  # the whole company, counted in shares of the quoted line
    stock_price: Optional[float]
    ev_revenue: Optional[float]
    ev_ebitda: Optional[float]
    ev_ebit: Optional[float]
    price_earnings: Optional[float]
    price_book: Optional[float]
    price_sales: Optional[float]
    revenue_growth: Optional[float]
    ebitda_margin: Optional[float]
    net_margin: Optional[float]
    roe: Optional[float]
    roa: Optional[float]

class TradingCompsAnalyzer:
    def __init__(self):
        if fy is None:
            raise ImportError("yfinance required: pip install yfinance")
        self.left_out: Dict[str, str] = {}  # ticker -> why its figures could not be read
        self._rates: Dict[Any, Any] = {}    # exchange rates of this run

        self.industry_tickers = {
            'Technology': ['AAPL', 'MSFT', 'GOOGL', 'AMZN', 'META', 'NVDA', 'ADBE', 'CRM', 'ORCL', 'IBM'],
            'Healthcare': ['UNH', 'JNJ', 'PFE', 'ABBV', 'TMO', 'ABT', 'DHR', 'BMY', 'LLY', 'AMGN'],
            'Financial Services': ['JPM', 'BAC', 'WFC', 'C', 'GS', 'MS', 'BLK', 'SCHW', 'USB', 'PNC'],
            'Industrials': ['BA', 'HON', 'UNP', 'CAT', 'GE', 'MMM', 'LMT', 'RTX', 'DE', 'EMR'],
            'Consumer Discretionary': ['AMZN', 'TSLA', 'HD', 'NKE', 'MCD', 'LOW', 'SBUX', 'TGT', 'TJX', 'F'],
            'Consumer Staples': ['WMT', 'PG', 'KO', 'PEP', 'COST', 'PM', 'MO', 'CL', 'MDLZ', 'KMB'],
            'Energy': ['XOM', 'CVX', 'COP', 'SLB', 'EOG', 'PXD', 'MPC', 'PSX', 'VLO', 'OXY'],
            'Materials': ['LIN', 'APD', 'SHW', 'ECL', 'DD', 'NEM', 'FCX', 'NUE', 'VMC', 'MLM']
        }

    def fetch_comp_data(self, ticker: str) -> Optional[TradingComp]:
        """Figures of one company; None, with the reason in `left_out`, when they cannot be had."""
        with _quiet_stdout():
            return self._fetch_comp_data(ticker)

    def _rate(self, currency: str, target: str) -> Optional[float]:
        """Today's exchange rate, asked for once; None when there is none (what needs it is then left out)."""
        if currency == target:
            return 1.0
        pair = (currency, target)
        if pair not in self._rates:
            try:
                with _quiet_stdout():
                    self._rates[pair] = fy.fx_rate(currency, target)
            except Exception as e:
                print(f"No exchange rate {currency}-{target}: {type(e).__name__}: {e}", file=sys.stderr)
                self._rates[pair] = None
        return self._rates[pair]

    def missing_rates(self) -> List[str]:
        return sorted(f'{a}-{b}' for (a, b), rate in self._rates.items() if rate is None and a and b)

    def _fetch_comp_data(self, ticker: str) -> Optional[TradingComp]:
        try:
            info = fy.info(ticker)
            if not info:
                raise LookupError("not found on Yahoo Finance")
            info = fy.with_quote(info, fy.quotes([ticker]).get(ticker))
            market_cap = _num(info.get('marketCap'))
            if not market_cap or market_cap <= 0:
                raise LookupError("Yahoo Finance has no market value for it")
            info.update(fy.company_multiples(ticker, info, self._rates))

            currency = fy.major_currency(info.get('currency'))[0]
            reported = fy.major_currency(info.get('financialCurrency'))[0] or currency
            rate = self._rate(reported, currency)  # statement figures -> the currency of the price

            def stated(key):
                value = _num(info.get(key))
                return value * rate if value is not None and rate else None

            def percent(key):
                value = _num(info.get(key))
                return value * 100 if value is not None else None

            total_debt, cash = stated('totalDebt'), stated('totalCash')
            enterprise_value = None
            if total_debt is not None or cash is not None:
                enterprise_value = market_cap + (total_debt or 0) - (cash or 0)
                totals = fy.balance_totals(ticker)  # {} when Yahoo has no balance sheet
                others = (_num(totals.get('preferred')) or 0) + (_num(totals.get('minority')) or 0)
                if others:
                    book_rate = self._rate(fy.major_currency(totals.get('currency'))[0] or reported, currency)
                    enterprise_value = enterprise_value + others * book_rate if book_rate else None

            revenue_ltm = stated('totalRevenue')
            ebitda_ltm = stated('ebitda')
            # Yahoo's profile has no EBIT: its operating margin times revenue is one.
            operating_margin = _num(info.get('operatingMargins'))
            ebit_ltm = None
            if revenue_ltm is not None and operating_margin is not None:
                ebit_ltm = revenue_ltm * operating_margin
            net_income_ltm = stated('netIncomeToCommon')
            profit_margin = _num(info.get('profitMargins'))
            if net_income_ltm is None and revenue_ltm is not None and profit_margin is not None:
                net_income_ltm = revenue_ltm * profit_margin

            revenue_growth = percent('revenueGrowth')
            ebitda_margin = _ratio(ebitda_ltm, revenue_ltm)
            net_margin = _ratio(net_income_ltm, revenue_ltm)
            ebitda_margin = ebitda_margin * 100 if ebitda_margin is not None else None
            net_margin = net_margin * 100 if net_margin is not None else None
            roe = percent('returnOnEquity')
            roa = percent('returnOnAssets')

            shares_outstanding = fy.quoted_shares(info)
            stock_price = _num(info.get('currentPrice')) or _num(info.get('regularMarketPrice'))
            if stock_price is not None:
                stock_price /= fy.major_currency(info.get('currency'))[1]
            ev_revenue = _ratio(enterprise_value, revenue_ltm)
            ev_ebitda = _ratio(enterprise_value, ebitda_ltm)
            ev_ebit = _ratio(enterprise_value, ebit_ltm)
            price_earnings = _num(info.get('trailingPE'))
            price_book = _num(info.get('priceToBook'))
            price_sales = _ratio(market_cap, revenue_ltm)

            return TradingComp(
                ticker=ticker,
                company_name=info.get('longName') or info.get('shortName') or ticker,
                currency=currency,
                market_cap=market_cap,
                enterprise_value=enterprise_value,
                revenue_ltm=revenue_ltm,
                ebitda_ltm=ebitda_ltm,
                ebit_ltm=ebit_ltm,
                net_income_ltm=net_income_ltm,
                total_debt=total_debt,
                cash=cash,
                shares_outstanding=shares_outstanding,
                stock_price=stock_price,
                ev_revenue=ev_revenue,
                ev_ebitda=ev_ebitda,
                ev_ebit=ev_ebit,
                price_earnings=price_earnings,
                price_book=price_book,
                price_sales=price_sales,
                revenue_growth=revenue_growth,
                ebitda_margin=ebitda_margin,
                net_margin=net_margin,
                roe=roe,
                roa=roa
            )

        except Exception as e:
            self.left_out[ticker] = (str(e).strip().splitlines() or [type(e).__name__])[0][:200]
            print(f"Error fetching {ticker}: {type(e).__name__}: {self.left_out[ticker]}")  # stderr, see fetch_comp_data
            return None

    def find_comparables(self, industry: str, custom_tickers: Optional[List[str]] = None) -> List[TradingComp]:
        """Find public company comparables"""

        tickers = custom_tickers or self.industry_tickers.get(industry, [])

        comps = []
        for ticker in tickers:
            comp = self.fetch_comp_data(ticker)
            if comp and comp.market_cap > 0:
                comps.append(comp)

        return comps

    def calculate_statistics(self, comps: List[TradingComp]) -> Dict[str, Dict[str, float]]:
        """Statistics of each measure over the companies that have it.

        A multiple of a loss or of negative equity means nothing and is left out; growth, margins and returns count
        whatever their sign.
        """

        def calc_stats(values: List[Optional[float]], name: str, signed: bool = False) -> Dict[str, Any]:
            clean_vals = [v for v in values if v is not None and math.isfinite(v) and (signed or v > 0)]
            if not clean_vals:
                return {f'{name}_mean': None, f'{name}_median': None, f'{name}_min': None,
                       f'{name}_max': None, f'{name}_std': None, f'{name}_count': 0,
                       f'{name}_q1': None, f'{name}_q3': None}  # same keys as the filled case

            return {
                f'{name}_mean': mean(clean_vals),
                f'{name}_median': median(clean_vals),
                f'{name}_min': min(clean_vals),
                f'{name}_max': max(clean_vals),
                f'{name}_std': stdev(clean_vals) if len(clean_vals) > 1 else None,
                f'{name}_count': len(clean_vals),
                f'{name}_q1': float(np.percentile(clean_vals, 25)),
                f'{name}_q3': float(np.percentile(clean_vals, 75))
            }

        stats = {}

        stats['ev_revenue'] = calc_stats([c.ev_revenue for c in comps], 'ev_revenue')
        stats['ev_ebitda'] = calc_stats([c.ev_ebitda for c in comps], 'ev_ebitda')
        stats['ev_ebit'] = calc_stats([c.ev_ebit for c in comps], 'ev_ebit')
        stats['price_earnings'] = calc_stats([c.price_earnings for c in comps], 'pe')
        stats['price_book'] = calc_stats([c.price_book for c in comps], 'pb')
        stats['price_sales'] = calc_stats([c.price_sales for c in comps], 'ps')
        stats['revenue_growth'] = calc_stats([c.revenue_growth for c in comps], 'rev_growth', signed=True)
        stats['ebitda_margin'] = calc_stats([c.ebitda_margin for c in comps], 'ebitda_margin', signed=True)
        stats['net_margin'] = calc_stats([c.net_margin for c in comps], 'net_margin', signed=True)
        stats['roe'] = calc_stats([c.roe for c in comps], 'roe', signed=True)

        return stats

    def apply_trading_multiples(self, target_financials: Dict[str, float],
                                comps: List[TradingComp]) -> Dict[str, Any]:
        """Apply trading multiples to target.

        The ev_* values are enterprise values, the pe_* ones values of the shares. `net_debt` in target_financials
        (what an enterprise value holds beyond the shares) turns the P/E one into an enterprise value. The blended
        value takes one figure per method, its median, all of them enterprise values.
        """

        stats = self.calculate_statistics(comps)
        valuations = {}

        def apply(metric: str, group: str, name: str, parts: List[str]) -> None:
            amount = _num(target_financials.get(metric))
            if amount is None or amount <= 0:
                return  # no value follows from a loss
            for part in parts:
                multiple = stats[group][f'{name}_{part}']
                if multiple is not None:
                    valuations[f'{name}_{part}'] = amount * multiple

        apply('revenue', 'ev_revenue', 'ev_revenue', ['median', 'mean', 'q1', 'q3'])
        apply('ebitda', 'ev_ebitda', 'ev_ebitda', ['median', 'mean', 'q1', 'q3'])
        apply('ebit', 'ev_ebit', 'ev_ebit', ['median', 'mean'])
        apply('net_income', 'price_earnings', 'pe', ['median', 'mean'])
        net_debt = _num(target_financials.get('net_debt'))
        if net_debt is not None and 'pe_median' in valuations:
            valuations['pe_plus_net_debt_median'] = valuations['pe_median'] + net_debt

        per_method = [valuations[k] for k in ('ev_revenue_median', 'ev_ebitda_median', 'ev_ebit_median',
                                              'pe_plus_net_debt_median') if k in valuations]
        if per_method:
            valuations['blended_median'] = median(per_method)
            valuations['blended_mean'] = mean(per_method)

        return {
            'valuations': valuations,
            'multiples_used': stats,
            'comp_count': len(comps)
        }

    def build_comp_table(self, comps: List[TradingComp], target_metrics: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """Build formatted trading comp table; market cap and EV in millions of US dollars, whatever the listing."""

        def usd_millions(comp: TradingComp, amount: Optional[float]) -> Optional[float]:
            rate = self._rate(comp.currency, 'USD')
            return amount * rate / 1_000_000 if amount is not None and rate else None

        def middle(values: List[Optional[float]]) -> Optional[float]:
            known = [v for v in values if v is not None]
            return median(known) if known else None

        table_data = []
        for comp in comps:
            row = {
                'Ticker': comp.ticker,
                'Company': comp.company_name,
                'Market Cap ($M)': usd_millions(comp, comp.market_cap),
                'EV ($M)': usd_millions(comp, comp.enterprise_value),
                'EV/Revenue': comp.ev_revenue,
                'EV/EBITDA': comp.ev_ebitda,
                'EV/EBIT': comp.ev_ebit,
                'P/E': comp.price_earnings,
                'P/B': comp.price_book,
                'P/S': comp.price_sales,
                'Rev Growth (%)': comp.revenue_growth,
                'EBITDA Margin (%)': comp.ebitda_margin,
                'Net Margin (%)': comp.net_margin,
                'ROE (%)': comp.roe
            }
            table_data.append(row)

        stats = self.calculate_statistics(comps)

        summary_row = {
            'Ticker': 'MEDIAN',
            'Company': '',
            'Market Cap ($M)': middle([r['Market Cap ($M)'] for r in table_data]),
            'EV ($M)': middle([r['EV ($M)'] for r in table_data]),
            'EV/Revenue': stats['ev_revenue']['ev_revenue_median'],
            'EV/EBITDA': stats['ev_ebitda']['ev_ebitda_median'],
            'EV/EBIT': stats['ev_ebit']['ev_ebit_median'],
            'P/E': stats['price_earnings']['pe_median'],
            'P/B': stats['price_book']['pb_median'],
            'P/S': stats['price_sales']['ps_median'],
            'Rev Growth (%)': stats['revenue_growth']['rev_growth_median'],
            'EBITDA Margin (%)': stats['ebitda_margin']['ebitda_margin_median'],
            'Net Margin (%)': stats['net_margin']['net_margin_median'],
            'ROE (%)': stats['roe']['roe_median']
        }

        result = {
            'comparables': table_data,
            'summary_statistics': {
                'median': summary_row,
                'detailed_stats': stats
            },
            'comp_count': len(comps),
            'as_of_date': datetime.now().strftime('%Y-%m-%d')
        }

        if target_metrics:
            valuation_result = self.apply_trading_multiples(target_metrics, comps)
            result['target_valuation'] = valuation_result

        return result

    def regression_analysis(self, comps: List[TradingComp], x_metric: str = 'ebitda_margin',
                           y_metric: str = 'ev_ebitda') -> Dict[str, Any]:
        """Perform regression analysis on comp set"""

        x_vals = []
        y_vals = []

        for comp in comps:
            x = getattr(comp, x_metric, None)
            y = getattr(comp, y_metric, None)

            if x and y and x > 0 and y > 0 and not np.isnan(x) and not np.isnan(y):
                x_vals.append(x)
                y_vals.append(y)

        if len(x_vals) < 3:
            return {'error': 'Insufficient data for regression'}

        coefficients = np.polyfit(x_vals, y_vals, 1)
        slope, intercept = coefficients

        y_pred = [slope * x + intercept for x in x_vals]
        residuals = [y - yp for y, yp in zip(y_vals, y_pred)]
        ss_res = sum(r**2 for r in residuals)
        ss_tot = sum((y - mean(y_vals))**2 for y in y_vals)
        r_squared = 1 - (ss_res / ss_tot) if ss_tot > 0 else 0

        return {
            'slope': slope,
            'intercept': intercept,
            'r_squared': r_squared,
            'x_metric': x_metric,
            'y_metric': y_metric,
            'data_points': len(x_vals),
            'x_values': x_vals,
            'y_values': y_vals
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `trading_comps.py calculate <flat-params-json>` (argv length 3). The native form
# is `trading_comps target_ticker comp_tickers_json [currency]`, so a service-style call is translated here and then
# falls through to the native dispatch. Any other argv shape is untouched.
_SERVICE_COMMANDS = ("calculate",)


def _service_argv(argv):
    import json
    if len(argv) != 3 or argv[1] not in _SERVICE_COMMANDS:
        return argv
    try:
        p = json.loads(argv[2])
    except ValueError:
        return argv
    if not isinstance(p, dict):
        return argv
    target = str(p.get("target_ticker", p.get("ticker", ""))).strip().upper()
    peers = p.get("comp_tickers", p.get("peers", []))
    if isinstance(peers, str):
        # The panel sends the peer box as a comma/space separated string.
        peers = peers.replace(";", ",").replace(" ", ",").split(",")
    tickers = []
    for t in peers if isinstance(peers, list) else []:
        t = str(t).strip().upper()
        if t and t != target and t not in tickers:
            tickers.append(t)
    return [argv[0], "trading_comps", target, json.dumps(tickers), str(p.get("currency") or "")]
# ---- service ABI shim (MAAnalyticsService) END ----


def _result_notes(target_ticker: str, target: Optional[TradingComp], valued: bool, comps: List[TradingComp],
                  currency: str, left_out: Dict[str, str], missing_rates: List[str]) -> List[str]:
    """What a reader of the table needs to know: currencies, how the values were made, what is missing."""
    notes = []
    if target is None:
        notes.append(f"No value for {target_ticker}: {left_out.get(target_ticker, 'its figures could not be read')}.")
    elif not valued:
        notes.append(f"No value for {target_ticker}: it has no positive revenue, EBITDA, EBIT or net income that a "
                     "multiple of these companies applies to.")
    else:
        notes.append(f"The values of {target_ticker} are enterprise values in {currency}. The P/E ones are values of "
                     "its shares; with its net debt added they compare with the others. The blended value is the "
                     "median of the methods' medians.")
    if any(c.currency != 'USD' for c in comps):
        notes.append("Market cap and EV of every company are in US dollars, at today's exchange rates.")
    if missing_rates:
        notes.append(f"No exchange rate today for {', '.join(missing_rates)}: the figures that need it are left out "
                     "or stay in the company's own currency.")
    missing = [f'{t} ({why})' for t, why in left_out.items() if t != target_ticker]
    if missing:
        notes.append('Not included: ' + '; '.join(missing) + '.')
    return notes


def main():
    """CLI entry point - outputs JSON for C++ integration"""
    import json

    sys.argv = _service_argv(sys.argv)
    if len(sys.argv) < 2:
        result = {
            "success": False,
            "error": "No command specified. Usage: trading_comps.py <command> [args...]"
        }
        print(json.dumps(result))
        sys.exit(1)

    command = sys.argv[1]
    analyzer = TradingCompsAnalyzer()

    try:
        if command == "trading_comps":
            # Host sends: "trading_comps" target_ticker comp_tickers_json [currency of the target's values]
            if len(sys.argv) < 4:
                raise ValueError("Target ticker and comp tickers required")

            target_ticker = sys.argv[2]
            comp_tickers = json.loads(sys.argv[3])
            if not comp_tickers:
                raise ValueError("Enter at least one comparable company")
            wanted = fy.major_currency(sys.argv[4])[0] if len(sys.argv) > 4 else ''

            # Fetch target data
            target_comp = analyzer.fetch_comp_data(target_ticker)
            target_financials = {}
            currency = ''
            if target_comp:
                currency = target_comp.currency
                rate = analyzer._rate(currency, wanted) if wanted else None
                if rate:
                    currency = wanted
                target_financials = {
                    'revenue': target_comp.revenue_ltm,
                    'ebitda': target_comp.ebitda_ltm,
                    'ebit': target_comp.ebit_ltm,
                    'net_income': target_comp.net_income_ltm,
                    'net_debt': None if target_comp.enterprise_value is None
                                else target_comp.enterprise_value - target_comp.market_cap,
                }
                target_financials = {k: v * (rate or 1.0) for k, v in target_financials.items() if v is not None}

            # Fetch comps
            comps = []
            for ticker in comp_tickers:
                comp = analyzer.fetch_comp_data(ticker)
                if comp and comp.market_cap > 0:
                    comps.append(comp)

            if not comps:
                reasons = '; '.join(f'{t}: {why}' for t, why in analyzer.left_out.items() if t != target_ticker)
                raise ValueError(f'No market data for any comparable company. {reasons}'.strip())
            comp_table = analyzer.build_comp_table(comps, target_financials if target_financials else None)
            comp_table['target_ticker'] = target_ticker
            valued = bool(comp_table.get('target_valuation', {}).get('valuations'))
            if valued:
                comp_table['currency'] = currency  # of the target's values
            comp_table['notes'] = _result_notes(target_ticker, target_comp, valued, comps, currency,
                                                analyzer.left_out, analyzer.missing_rates())
            print(json.dumps({"success": True, "data": comp_table}, default=str))

        elif command == "find_comps":
            # find_comparables(industry)
            if len(sys.argv) < 3:
                raise ValueError("Industry required")

            industry = sys.argv[2]
            comps = analyzer.find_comparables(industry)

            result = {
                "success": True,
                "data": [asdict(c) for c in comps],
                "count": len(comps)
            }
            print(json.dumps(result))

        elif command == "build_table":
            # build_comp_table(industry, target_financials)
            if len(sys.argv) < 4:
                raise ValueError("Industry and target financials required")

            industry = sys.argv[2]
            target_financials = json.loads(sys.argv[3])

            comps = analyzer.find_comparables(industry)
            comp_table = analyzer.build_comp_table(comps, target_financials)

            result = {
                "success": True,
                "data": comp_table
            }
            print(json.dumps(result))

        else:
            result = {
                "success": False,
                "error": f"Unknown command: {command}. Available: trading_comps, find_comps, build_table"
            }
            print(json.dumps(result))
            sys.exit(1)

    except Exception as e:
        result = {
            "success": False,
            "error": str(e),
            "command": command
        }
        print(json.dumps(result))
        sys.exit(1)

if __name__ == '__main__':
    main()
