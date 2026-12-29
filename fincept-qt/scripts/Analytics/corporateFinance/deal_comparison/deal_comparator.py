"""Deal Comparison and Analysis Tool

A figure a deal does not state (blank or missing) is unknown, never zero: it is left out of every average, median,
percentile and ranking, and the result says how many deals state it.
"""
import math
from typing import Dict, Any, List, Optional
import numpy as np
from dataclasses import dataclass

@dataclass
class Deal:
    deal_id: str
    target_name: str
    acquirer_name: str
    deal_value: Optional[float]
    offer_price_per_share: Optional[float]
    premium_1day: Optional[float]
    payment_cash_pct: Optional[float]
    payment_stock_pct: Optional[float]
    ev_revenue: Optional[float]
    ev_ebitda: Optional[float]
    synergies: Optional[float]
    status: str
    industry: str
    announced_date: str


# ranking criterion -> the deal figure it orders by
RANK_FIGURES = {'premium': 'premium_1day', 'deal_value': 'deal_value', 'ev_revenue': 'ev_revenue',
                'ev_ebitda': 'ev_ebitda', 'synergies': 'synergies'}


def stated(deals: List[Deal], figure: str) -> List[float]:
    """The deals' values of `figure`, without the deals that do not state it."""
    return [v for v in (getattr(d, figure) for d in deals) if v is not None]


def _mean(values: List[float]) -> Optional[float]:
    return float(np.mean(values)) if values else None


def _median(values: List[float]) -> Optional[float]:
    return float(np.median(values)) if values else None


def _spread(values: List[float]) -> Dict[str, float]:
    return {'min': float(min(values)), 'max': float(max(values)), 'mean': _mean(values), 'median': _median(values)}


def _left_out_note(label: str, used: int, total: int) -> List[str]:
    """A note when some deals do not state a figure ([] when all do)."""
    if used == total:
        return []
    return [f"{label}: {used} of {total} deals state it; the others are left out."]


def payment_type(deal: Deal) -> Optional[str]:
    """'all_cash', 'all_stock' or 'mixed'; None when the deal does not state how it was paid."""
    cash, stock = deal.payment_cash_pct, deal.payment_stock_pct
    if not cash and not stock:
        return None
    if cash is not None and cash >= 100:
        return 'all_cash'
    if stock is not None and stock >= 100:
        return 'all_stock'
    return 'mixed'


def quartile_position(value: float, p25: float, p50: float, p75: float) -> str:
    if value < p25:
        return "below 25th percentile"
    if value < p50:
        return "between 25th and 50th percentile"
    if value < p75:
        return "between 50th and 75th percentile"
    return "above 75th percentile"


class DealComparator:
    """Compare multiple M&A deals side-by-side"""

    def compare_deals(self, deals: List[Deal]) -> Dict[str, Any]:
        """Compare multiple deals across key metrics"""

        if len(deals) < 2:
            raise ValueError("Need at least 2 deals to compare")

        comparison_table = []

        for deal in deals:
            comparison_table.append({
                'deal_id': deal.deal_id,
                'target': deal.target_name,
                'acquirer': deal.acquirer_name,
                'deal_value': deal.deal_value,
                'offer_price': deal.offer_price_per_share,
                'premium_1day': deal.premium_1day,
                'payment_cash_pct': deal.payment_cash_pct,
                'payment_stock_pct': deal.payment_stock_pct,
                'ev_revenue': deal.ev_revenue,
                'ev_ebitda': deal.ev_ebitda,
                'synergies': deal.synergies,
                'status': deal.status,
                'industry': deal.industry,
                'announced_date': deal.announced_date
            })

        statistics = {}
        for figure in ('deal_value', 'premium_1day', 'ev_revenue', 'ev_ebitda'):
            values = stated(deals, figure)
            if values:
                statistics[figure] = {**_spread(values), 'count': len(values)}

        return {
            'num_deals': len(deals),
            'comparison_table': comparison_table,
            'statistics': statistics
        }

    def rank_deals(self, deals: List[Deal],
                  criteria: str = 'premium') -> Dict[str, Any]:
        """Rank deals by one figure, highest first. Deals that do not state it follow without a rank."""

        if criteria not in RANK_FIGURES:
            raise ValueError(f"Invalid criteria. Choose from: {list(RANK_FIGURES.keys())}")

        figure = RANK_FIGURES[criteria]
        with_figure = sorted((d for d in deals if getattr(d, figure) is not None),
                             key=lambda d: getattr(d, figure), reverse=True)
        without = [d for d in deals if getattr(d, figure) is None]

        rankings = []
        for rank, deal in enumerate(with_figure, 1):
            rankings.append({
                'rank': rank,
                'deal_id': deal.deal_id,
                'target': deal.target_name,
                'acquirer': deal.acquirer_name,
                'metric_value': getattr(deal, figure)
            })
        for deal in without:
            rankings.append({
                'rank': None,
                'deal_id': deal.deal_id,
                'target': deal.target_name,
                'acquirer': deal.acquirer_name,
                'metric_value': None
            })

        return {
            'ranking_criteria': criteria,
            'rankings': rankings,
            'ranked': len(with_figure)
        }

    def payment_structure_analysis(self, deals: List[Deal]) -> Dict[str, Any]:
        """Analyze payment structures across the deals that state one"""

        types = [t for t in (payment_type(d) for d in deals) if t is not None]
        counts = {t: types.count(t) for t in ('all_cash', 'all_stock', 'mixed')}

        return {
            'total_deals': len(deals),
            'deals_with_payment_mix': len(types),
            'all_cash_deals': counts['all_cash'],
            'all_stock_deals': counts['all_stock'],
            'mixed_deals': counts['mixed'],
            'average_cash_pct': _mean(stated(deals, 'payment_cash_pct')),
            'average_stock_pct': _mean(stated(deals, 'payment_stock_pct')),
            'distribution': {f'{t}_pct': (n / len(types) * 100) if types else None for t, n in counts.items()}
        }

    def industry_analysis(self, deals: List[Deal]) -> Dict[str, Any]:
        """Analyze deals by industry"""

        industry_groups = {}

        for deal in deals:
            if deal.industry not in industry_groups:
                industry_groups[deal.industry] = []
            industry_groups[deal.industry].append(deal)

        industry_stats = {}

        for industry, industry_deals in industry_groups.items():
            deal_values = stated(industry_deals, 'deal_value')
            premiums = stated(industry_deals, 'premium_1day')

            industry_stats[industry] = {
                'count': len(industry_deals),
                'total_value': sum(deal_values),
                'avg_deal_value': _mean(deal_values),
                'premium_count': len(premiums),
                'avg_premium': _mean(premiums),
                'median_premium': _median(premiums)
            }

        return {
            'industries': list(industry_groups.keys()),
            'industry_statistics': industry_stats
        }

    def premium_benchmarking(self, target_deal: Deal,
                           comparable_deals: List[Deal]) -> Dict[str, Any]:
        """Benchmark target deal premium against the comparables that state one"""

        target_premium = target_deal.premium_1day
        if target_premium is None:
            raise ValueError("Enter the premium of the deal to benchmark.")
        comp_premiums = stated(comparable_deals, 'premium_1day')
        if not comp_premiums:
            raise ValueError("None of the deals states a premium, so there is nothing to compare with. "
                             "Fill in the premium of at least one deal.")

        percentile_25 = float(np.percentile(comp_premiums, 25))
        percentile_50 = float(np.percentile(comp_premiums, 50))
        percentile_75 = float(np.percentile(comp_premiums, 75))

        return {
            'target_deal': {
                'deal_id': target_deal.deal_id,
                'target': target_deal.target_name,
                'premium': target_premium
            },
            'comparable_premiums': {
                '25th_percentile': percentile_25,
                'median': percentile_50,
                '75th_percentile': percentile_75,
                'mean': _mean(comp_premiums),
                'min': float(min(comp_premiums)),
                'max': float(max(comp_premiums))
            },
            'target_position': quartile_position(target_premium, percentile_25, percentile_50, percentile_75),
            'above_median': target_premium > percentile_50,
            'num_comparables': len(comp_premiums)
        }

    def valuation_multiple_comparison(self, deals: List[Deal],
                                     multiple_type: str = 'ev_ebitda') -> Dict[str, Any]:
        """Compare valuation multiples across deals"""

        if multiple_type == 'ev_ebitda':
            multiples = [(d.target_name, d.ev_ebitda) for d in deals if d.ev_ebitda is not None]
        elif multiple_type == 'ev_revenue':
            multiples = [(d.target_name, d.ev_revenue) for d in deals if d.ev_revenue is not None]
        else:
            raise ValueError("Invalid multiple_type. Use 'ev_ebitda' or 'ev_revenue'")

        if not multiples:
            return {'error': f'No {multiple_type} data available for deals'}

        companies, values = zip(*multiples)

        return {
            'multiple_type': multiple_type,
            'deals': [{'company': c, 'multiple': v} for c, v in multiples],
            'statistics': {
                'min': min(values),
                'max': max(values),
                'mean': np.mean(values),
                'median': np.median(values),
                'std': np.std(values)
            },
            'num_deals_with_data': len(multiples)
        }

    def synergy_analysis(self, deals: List[Deal]) -> Dict[str, Any]:
        """Analyze synergies across deals"""

        deals_with_synergies = [d for d in deals if d.synergies is not None]

        if not deals_with_synergies:
            return {'error': 'No synergy data available'}

        synergies = [d.synergies for d in deals_with_synergies]
        synergy_pct = [(d.synergies / d.deal_value * 100) for d in deals_with_synergies if d.deal_value]

        return {
            'deals_with_synergy_data': len(deals_with_synergies),
            'total_synergies': sum(synergies),
            'synergy_statistics': _spread(synergies),
            'synergy_as_pct_of_deal': _spread(synergy_pct) if synergy_pct else None
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `deal_comparator.py <command> <flat-params-json>` (argv length 3, the JSON being an
# OBJECT such as {"deals": [...]}). The native forms are positional and take the deals array itself
# (`compare <deals>`, `rank <deals> <criteria>`, `benchmark <target_deal> <comparables>`, `payment_analysis <deals>`,
# `industry_analysis <deals>`), so a service-style call is translated here and then falls through to the native
# dispatch. Native invocations (JSON array / extra args) are untouched.
_SERVICE_COMMANDS = ("compare", "rank", "benchmark", "payment_structures", "industry")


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
    deals = p.get("deals")
    if not isinstance(deals, list):
        deals = []
    if argv[1] == "compare":
        return [argv[0], "compare", json.dumps(deals)]
    if argv[1] == "rank":
        return [argv[0], "rank", json.dumps(deals), str(p.get("criteria", "premium"))]
    if argv[1] == "benchmark":
        comparables = p.get("comparables")
        if not isinstance(comparables, list):
            comparables = []
        premium = p.get("target_premium")
        if not isinstance(premium, (int, float)) or isinstance(premium, bool):
            premium = None  # reported as a missing input, not benchmarked as 0 %
        # Deal premiums are in percent; the panel sends the target premium as a fraction.
        target = {"target_name": str(p.get("target_name", "Target")),
                  "premium_1day": float(premium) * 100.0 if premium is not None else None}
        return [argv[0], "benchmark", json.dumps(target), json.dumps(comparables)]
    native = "payment_analysis" if argv[1] == "payment_structures" else "industry_analysis"
    return [argv[0], native, json.dumps(deals)]
# ---- service ABI shim (MAAnalyticsService) END ----


def main():
    """CLI entry point - outputs JSON for C++ integration"""
    import sys
    import json

    sys.argv = _service_argv(sys.argv)
    if len(sys.argv) < 2:
        result = {"success": False, "error": "No command specified"}
        print(json.dumps(result))
        sys.exit(1)

    command = sys.argv[1]

    def _figure(d, *keys):
        """The first of `keys` the deal states, as a number; None when it states none of them."""
        for key in keys:
            v = d.get(key)
            if v is None or (isinstance(v, str) and not v.strip()):
                continue
            try:
                number = float(v)
            except (TypeError, ValueError):
                raise ValueError(f"{d.get('target_name') or d.get('target') or 'A deal'}: "
                                 f"{key} is not a number ({v!r}).")
            if math.isfinite(number):
                return number
        return None

    def _parse_deals(deals_data):
        """Parse deal dicts into Deal objects"""
        deals = []
        for d in deals_data:
            deals.append(Deal(
                deal_id=d.get('deal_id', ''),
                target_name=d.get('target_name', d.get('target', '')),
                acquirer_name=d.get('acquirer_name', d.get('acquirer', '')),
                deal_value=_figure(d, 'deal_value'),
                offer_price_per_share=_figure(d, 'offer_price_per_share', 'offer_price'),
                premium_1day=_figure(d, 'premium_1day', 'premium'),
                payment_cash_pct=_figure(d, 'payment_cash_pct', 'cash_pct'),
                payment_stock_pct=_figure(d, 'payment_stock_pct', 'stock_pct'),
                ev_revenue=_figure(d, 'ev_revenue'),
                ev_ebitda=_figure(d, 'ev_ebitda'),
                synergies=_figure(d, 'synergies'),
                status=d.get('status', d.get('deal_status', '')),
                industry=d.get('industry', ''),
                announced_date=d.get('announced_date', d.get('announcement_date', ''))
            ))
        return deals

    def _safe(v):
        """Convert numpy types and non-finite floats to JSON-safe values"""
        try:
            import numpy as np
            if isinstance(v, (np.floating, np.integer)):
                v = v.item()
        except ImportError:
            pass
        if isinstance(v, float) and (v != v or v == float('inf') or v == float('-inf')):
            return None
        return v

    try:
        if command == "compare":
            # { comparison: {names: [...], metric: [v1, v2, ...]}, summary: {metric: value} }, null = not stated
            if len(sys.argv) < 3:
                raise ValueError("Deals data required")

            deals_data = json.loads(sys.argv[2])
            deals = _parse_deals(deals_data)

            if len(deals) < 2:
                raise ValueError("Comparing needs at least two deals.")

            # metric -> list of values per deal (in deal order); `names` labels them
            comparison = {'names': [f"{d.target_name} ({d.acquirer_name})" if d.acquirer_name else d.target_name
                                    for d in deals]}
            for metric in ('deal_value', 'premium_1day', 'ev_revenue', 'ev_ebitda',
                           'synergies', 'payment_cash_pct', 'payment_stock_pct'):
                comparison[metric] = [_safe(getattr(d, metric)) for d in deals]

            premiums = stated(deals, 'premium_1day')
            summary = {
                'num_deals': len(deals),
                'avg_deal_value': _mean(stated(deals, 'deal_value')),
                'avg_premium': _mean(premiums),
                'median_premium': _median(premiums),
                'premium_count': len(premiums),
            }
            ev_revenues = stated(deals, 'ev_revenue')
            ev_ebitdas = stated(deals, 'ev_ebitda')
            synergies_list = stated(deals, 'synergies')
            if ev_revenues:
                summary['avg_ev_revenue'] = _mean(ev_revenues)
            if ev_ebitdas:
                summary['avg_ev_ebitda'] = _mean(ev_ebitdas)
            if synergies_list:
                summary['total_synergies'] = float(sum(synergies_list))

            analysis = {
                'comparison': comparison,
                'summary': summary,
                'num_deals': len(deals),
            }
            notes = _left_out_note("1-day premium", len(premiums), len(deals))
            if notes:
                analysis['notes'] = notes

            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "rank":
            # { rankings: [{rank, target_name, acquirer_name, premium_1day, deal_value, ...}] }, highest first
            if len(sys.argv) < 4:
                raise ValueError("Deals data and criteria required")

            deals_data = json.loads(sys.argv[2])
            criteria = sys.argv[3]
            deals = _parse_deals(deals_data)
            if criteria not in RANK_FIGURES:
                raise ValueError(f"Unknown ranking criterion: {criteria}. Choose from: {', '.join(RANK_FIGURES)}")
            figure = RANK_FIGURES[criteria]

            # Deals that do not state the figure cannot be ranked: they follow without a rank.
            order = sorted((d for d in deals if getattr(d, figure) is not None),
                           key=lambda d: getattr(d, figure), reverse=True)
            ranked = len(order)
            order += [d for d in deals if getattr(d, figure) is None]

            rankings = []
            for i, d in enumerate(order):
                row = {
                    'rank': i + 1 if i < ranked else None,
                    'deal_id': d.deal_id,
                    'target_name': d.target_name,
                    'acquirer_name': d.acquirer_name,
                    'premium_1day': _safe(d.premium_1day),
                    'deal_value': _safe(d.deal_value),
                    'ev_revenue': _safe(d.ev_revenue),
                    'ev_ebitda': _safe(d.ev_ebitda),
                    'synergies': _safe(d.synergies),
                    'synergy_value': _safe(d.synergies),  # older name of the same figure
                }
                rankings.append(row)

            analysis = {
                'ranking_criteria': criteria,
                'ranking_figure': figure,
                'rankings': rankings,
            }
            if ranked == 0:
                analysis['notes'] = ["None of the deals states this figure, so nothing is ranked."]
            elif ranked < len(deals):
                analysis['notes'] = [f"{ranked} of {len(deals)} deals state this figure; the others are listed last, "
                                     "without a rank."]
            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "benchmark":
            # { premium_comparison: {target, median, percentile, ...}, insight: str }
            if len(sys.argv) < 4:
                raise ValueError("Target deal and comparable deals required")

            target = _parse_deals([json.loads(sys.argv[2])])[0]
            comparable_deals = _parse_deals(json.loads(sys.argv[3]))

            bench = DealComparator().premium_benchmarking(target, comparable_deals)
            spread = bench['comparable_premiums']
            comp_premiums = stated(comparable_deals, 'premium_1day')
            target_premium = float(target.premium_1day)
            p50 = spread['median']

            # Percentile rank of the target within the comparables that state a premium
            pct_below = float(np.mean([p < target_premium for p in comp_premiums]) * 100)

            count = len(comp_premiums)
            insight = (
                f"{target.target_name}'s acquisition premium of {target_premium:.1f}% is "
                f"{bench['target_position']} relative to {count} comparable deal{'s' if count != 1 else ''} "
                f"(median: {p50:.1f}%, mean: {spread['mean']:.1f}%). "
                f"{pct_below:.0f}% of them paid a lower premium."
            )

            analysis = {
                'premium_comparison': {
                    'target': target_premium,
                    'median': p50,
                    'mean': spread['mean'],
                    'percentile': pct_below,
                    'p25': spread['25th_percentile'],
                    'p75': spread['75th_percentile'],
                    'min': spread['min'],
                    'max': spread['max'],
                },
                'target_deal': {
                    'deal_id': target.deal_id,
                    'target_name': target.target_name,
                    'premium': target_premium,
                },
                'target_position': bench['target_position'],
                'above_median': bool(bench['above_median']),
                'num_comparables': len(comp_premiums),
                'insight': insight,
            }
            notes = _left_out_note("1-day premium", len(comp_premiums), len(comparable_deals))
            if len(comp_premiums) < 4:
                notes.append("Quartiles of fewer than four deals say little.")
            if notes:
                analysis['notes'] = notes

            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "payment_analysis":
            #   { distribution: {all_cash: count, all_stock: count, mixed: count, not_stated?: count},
            #     stats_by_type: {all_cash: {avg_premium, avg_value, count, premium_count}, ...} }
            if len(sys.argv) < 3:
                raise ValueError("Deals data required")

            deals_data = json.loads(sys.argv[2])
            deals = _parse_deals(deals_data)

            groups = {'all_cash': [], 'all_stock': [], 'mixed': [], 'not_stated': []}
            for d in deals:
                groups[payment_type(d) or 'not_stated'].append(d)
            not_stated = groups.pop('not_stated')

            # stats_by_type only for the types that occur
            stats_by_type = {}
            for name, group in groups.items():
                if not group:
                    continue
                premiums = stated(group, 'premium_1day')
                stats_by_type[name] = {
                    'count': len(group),
                    'avg_premium': _mean(premiums),
                    'premium_count': len(premiums),
                    'avg_value': _mean(stated(group, 'deal_value')),
                }

            distribution = {name: len(group) for name, group in groups.items()}
            if not_stated:
                distribution['not_stated'] = len(not_stated)
            analysis = {
                'total_deals': len(deals),
                'distribution': distribution,
                'stats_by_type': stats_by_type,
                'average_cash_pct': _mean(stated(deals, 'payment_cash_pct')),
                'average_stock_pct': _mean(stated(deals, 'payment_stock_pct')),
            }
            notes = (_left_out_note("Cash and stock share", len(deals) - len(not_stated), len(deals))
                     + _left_out_note("1-day premium", len(stated(deals, 'premium_1day')), len(deals)))
            if notes:
                analysis['notes'] = notes
            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "industry_analysis":
            #   { by_industry: {IndustryName: {count, avg_premium, avg_ev_revenue, avg_ev_ebitda, total_value}} }
            if len(sys.argv) < 3:
                raise ValueError("Deals data required")

            deals_data = json.loads(sys.argv[2])
            deals = _parse_deals(deals_data)

            # Group by industry
            industry_groups: dict = {}
            for d in deals:
                ind = d.industry or 'Unknown'
                if ind not in industry_groups:
                    industry_groups[ind] = []
                industry_groups[ind].append(d)

            by_industry = {}
            for ind, group in industry_groups.items():
                premiums = stated(group, 'premium_1day')
                deal_vals = stated(group, 'deal_value')

                by_industry[ind] = {
                    'count': len(group),
                    'avg_premium': _mean(premiums),
                    'median_premium': _median(premiums),
                    'premium_count': len(premiums),
                    'total_value': float(sum(deal_vals)),
                    'avg_deal_value': _mean(deal_vals),
                    'avg_ev_revenue': _mean(stated(group, 'ev_revenue')),
                    'avg_ev_ebitda': _mean(stated(group, 'ev_ebitda')),
                }

            analysis = {
                'by_industry': by_industry,
                'industries': list(industry_groups.keys()),
                'total_deals': len(deals),
            }
            notes = _left_out_note("1-day premium", len(stated(deals, 'premium_1day')), len(deals))
            if notes:
                analysis['notes'] = notes
            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "valuation_multiples":
            # Host sends: "valuation_multiples" deals_json multiple_type
            if len(sys.argv) < 3:
                raise ValueError("Deals data required")

            deals_data = json.loads(sys.argv[2])
            multiple_type = sys.argv[3] if len(sys.argv) > 3 else 'ev_ebitda'
            deals = _parse_deals(deals_data)
            comparator = DealComparator()

            analysis = comparator.valuation_multiple_comparison(deals, multiple_type=multiple_type)
            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        elif command == "synergy_analysis":
            # Host sends: "synergy_analysis" deals_json
            if len(sys.argv) < 3:
                raise ValueError("Deals data required")

            deals_data = json.loads(sys.argv[2])
            deals = _parse_deals(deals_data)
            comparator = DealComparator()

            analysis = comparator.synergy_analysis(deals)
            result = {"success": True, "data": analysis}
            print(json.dumps(result, default=str))

        else:
            result = {"success": False, "error": f"Unknown command: {command}. Available: compare, rank, benchmark, payment_analysis, industry_analysis, valuation_multiples, synergy_analysis"}
            print(json.dumps(result))
            sys.exit(1)

    except Exception as e:
        result = {"success": False, "error": str(e)}
        print(json.dumps(result))
        sys.exit(1)

if __name__ == '__main__':
    main()
