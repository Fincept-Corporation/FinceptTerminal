"""Exchange Ratio Calculations for Stock Mergers"""
from typing import Dict, Any, Optional, List
import numpy as np

class ExchangeRatioCalculator:
    """Calculate and analyze exchange ratios for stock-based M&A"""

    def __init__(self, acquirer_price: float, target_price: float):
        self.acquirer_price = acquirer_price
        self.target_price = target_price

    def calculate_fixed_exchange_ratio(self, offer_price_per_share: float) -> Dict[str, Any]:
        """Calculate fixed exchange ratio based on offer price"""

        exchange_ratio = offer_price_per_share / self.acquirer_price

        premium = ((offer_price_per_share - self.target_price) / self.target_price) * 100

        return {
            'exchange_ratio_type': 'fixed',
            'exchange_ratio': exchange_ratio,
            'acquirer_share_price': self.acquirer_price,
            'target_share_price': self.target_price,
            'offer_price_per_target_share': offer_price_per_share,
            'premium_to_target': premium,
            'shares_received_per_target_share': exchange_ratio
        }

    def calculate_fixed_value_exchange(self, offer_value_per_share: float,
                                      current_acquirer_price: float) -> Dict[str, Any]:
        """Calculate exchange ratio that maintains fixed value"""

        exchange_ratio = offer_value_per_share / current_acquirer_price

        original_ratio = offer_value_per_share / self.acquirer_price

        return {
            'exchange_ratio_type': 'fixed_value',
            'target_value': offer_value_per_share,
            'original_acquirer_price': self.acquirer_price,
            'current_acquirer_price': current_acquirer_price,
            'original_exchange_ratio': original_ratio,
            'current_exchange_ratio': exchange_ratio,
            'ratio_adjustment': exchange_ratio - original_ratio,
            'shares_received_per_target_share': exchange_ratio
        }

    def analyze_exchange_ratio_movement(self, exchange_ratio: float,
                                       acquirer_price_range: List[float],
                                       target_shares: float) -> Dict[str, Any]:
        """Analyze value movement across acquirer share price range"""

        analysis = []

        for price in acquirer_price_range:
            value_per_target_share = exchange_ratio * price
            total_value = value_per_target_share * target_shares
            premium = ((value_per_target_share - self.target_price) / self.target_price) * 100

            analysis.append({
                'acquirer_price': price,
                'value_per_target_share': value_per_target_share,
                'total_deal_value': total_value,
                'premium': premium,
                'price_change_vs_announcement': ((price - self.acquirer_price) / self.acquirer_price) * 100
            })

        return {
            'fixed_exchange_ratio': exchange_ratio,
            'target_shares_outstanding': target_shares,
            'price_scenarios': analysis,
            'value_range': {
                'min': min(s['total_deal_value'] for s in analysis),
                'max': max(s['total_deal_value'] for s in analysis),
                'at_announcement': exchange_ratio * self.acquirer_price * target_shares
            }
        }

    def relative_valuation_ratio(self, acquirer_eps: float, target_eps: float,
                                 target_shares: float,
                                 acquirer_shares: float) -> Dict[str, Any]:
        """Calculate exchange ratio based on relative valuations"""

        acquirer_pe = self.acquirer_price / acquirer_eps if acquirer_eps > 0 else 0
        target_pe = self.target_price / target_eps if target_eps > 0 else 0

        exchange_ratio_at_parity = (target_eps / acquirer_eps) if acquirer_eps > 0 else 0

        actual_ratio = self.target_price / self.acquirer_price

        new_shares_issued = exchange_ratio_at_parity * target_shares
        post_deal_shares = acquirer_shares + new_shares_issued
        post_deal_ownership_target = (new_shares_issued / post_deal_shares) * 100

        return {
            'acquirer_pe': acquirer_pe,
            'target_pe': target_pe,
            'acquirer_eps': acquirer_eps,
            'target_eps': target_eps,
            'exchange_ratio_at_eps_parity': exchange_ratio_at_parity,
            'current_market_ratio': actual_ratio,
            'ratio_premium_to_parity': ((actual_ratio / exchange_ratio_at_parity - 1) * 100) if exchange_ratio_at_parity > 0 else 0,
            'post_deal_target_ownership': post_deal_ownership_target
        }

    def contribution_based_ratio(self, acquirer_metrics: Dict[str, float],
                                target_metrics: Dict[str, float],
                                acquirer_shares: float,
                                target_shares: float) -> Dict[str, Any]:
        """Calculate exchange ratio based on contribution analysis"""

        total_revenue = acquirer_metrics.get('revenue', 0) + target_metrics.get('revenue', 0)
        total_ebitda = acquirer_metrics.get('ebitda', 0) + target_metrics.get('ebitda', 0)
        total_net_income = acquirer_metrics.get('net_income', 0) + target_metrics.get('net_income', 0)

        contributions = {}

        if total_revenue > 0:
            contributions['revenue'] = {
                'acquirer': (acquirer_metrics.get('revenue', 0) / total_revenue) * 100,
                'target': (target_metrics.get('revenue', 0) / total_revenue) * 100
            }

        if total_ebitda > 0:
            contributions['ebitda'] = {
                'acquirer': (acquirer_metrics.get('ebitda', 0) / total_ebitda) * 100,
                'target': (target_metrics.get('ebitda', 0) / total_ebitda) * 100
            }

        if total_net_income > 0:
            contributions['net_income'] = {
                'acquirer': (acquirer_metrics.get('net_income', 0) / total_net_income) * 100,
                'target': (target_metrics.get('net_income', 0) / total_net_income) * 100
            }

        avg_target_contribution = np.mean([c['target'] for c in contributions.values()])

        implied_exchange_ratio = (avg_target_contribution / 100) * acquirer_shares / target_shares if target_shares > 0 else 0

        market_ratio = self.target_price / self.acquirer_price

        return {
            'contributions': contributions,
            'average_target_contribution': avg_target_contribution,
            'implied_exchange_ratio': implied_exchange_ratio,
            'market_exchange_ratio': market_ratio,
            'ratio_premium_to_contribution': ((market_ratio / implied_exchange_ratio - 1) * 100) if implied_exchange_ratio > 0 else 0
        }

    def breakeven_exchange_ratio(self, acquirer_eps: float,
                                 target_eps: float,
                                 acquirer_shares: float,
                                 target_shares: float,
                                 synergies: float = 0) -> Dict[str, Any]:
        """Calculate exchange ratio that results in EPS breakeven"""

        acquirer_net_income = acquirer_eps * acquirer_shares
        target_net_income = target_eps * target_shares

        combined_ni = acquirer_net_income + target_net_income + synergies

        breakeven_ratio_results = []

        for ratio in np.linspace(0.5, 2.0, 50):
            new_shares = ratio * target_shares
            post_deal_shares = acquirer_shares + new_shares
            post_deal_eps = combined_ni / post_deal_shares

            accretion = ((post_deal_eps - acquirer_eps) / acquirer_eps) * 100

            breakeven_ratio_results.append({
                'exchange_ratio': ratio,
                'post_deal_eps': post_deal_eps,
                'accretion_dilution': accretion
            })

            if abs(accretion) < 0.01:
                breakeven_ratio = ratio
                break
        else:
            breakeven_ratio = None

        return {
            'breakeven_exchange_ratio': breakeven_ratio,
            'acquirer_standalone_eps': acquirer_eps,
            'sensitivity_analysis': breakeven_ratio_results,
            'synergies_assumed': synergies
        }

    def collar_analysis(self, base_exchange_ratio: float,
                       floor_price: float,
                       cap_price: float,
                       acquirer_price_scenarios: List[float]) -> Dict[str, Any]:
        """Analyze collar structure on exchange ratio"""

        scenarios = []

        for price in acquirer_price_scenarios:
            if price < floor_price:
                effective_ratio = base_exchange_ratio * (floor_price / self.acquirer_price)
            elif price > cap_price:
                effective_ratio = base_exchange_ratio * (cap_price / self.acquirer_price)
            else:
                effective_ratio = base_exchange_ratio

            value_per_share = effective_ratio * price

            scenarios.append({
                'acquirer_price': price,
                'effective_exchange_ratio': effective_ratio,
                'value_per_target_share': value_per_share,
                'collar_active': price < floor_price or price > cap_price
            })

        return {
            'base_exchange_ratio': base_exchange_ratio,
            'collar_floor': floor_price,
            'collar_cap': cap_price,
            'announcement_price': self.acquirer_price,
            'scenarios': scenarios
        }

# ---- service ABI shim (MAAnalyticsService) BEGIN ----
# The Qt MAAnalyticsService calls `exchange_ratio.py calculate <flat-params-json>` (argv length 3). The native form
# is `exchange_ratio acquirer_price target_price offer_premium_or_price`, so a service-style call is translated here
# and then falls through to the native dispatch. Any other argv shape is untouched.
_SERVICE_COMMANDS = ("calculate",)


def _svc_num(p, *keys, default=None):
    for k in keys:
        v = p.get(k)
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            return float(v)
    return default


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
    acquirer_price = _svc_num(p, "acquirer_price", default=0.0)
    target_price = _svc_num(p, "target_price", default=0.0)
    offer = _svc_num(p, "offer_price", default=None)
    if offer is None:
        premium = _svc_num(p, "premium", "offer_premium", default=0.0)
        if premium > 2.0:  # the panel sends fractions up to 2.0 (200 %)
            premium /= 100.0  # entered as a percentage
        # Pass an absolute offer price: the native CLI guesses premium-vs-price from the magnitude, which is
        # ambiguous for a deep-discount target.
        offer = target_price * (1.0 + premium)
    return [argv[0], "exchange_ratio", repr(acquirer_price), repr(target_price), repr(offer)]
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

    try:
        if command == "exchange_ratio":
            if len(sys.argv) < 5:
                raise ValueError("Acquirer price, target price, and offer premium required")

            acquirer_price = float(sys.argv[2])
            target_price = float(sys.argv[3])
            offer_premium_or_price = float(sys.argv[4])

            # Host sends offer_premium as a fraction (e.g. 0.30 for 30%).
            # Detect: if value < target_price * 0.5, it's likely a premium fraction.
            # If value >= target_price * 0.5, it's likely an absolute price.
            if offer_premium_or_price < target_price * 0.5:
                # It's a premium fraction: compute offer price
                offer_price = target_price * (1 + offer_premium_or_price)
            else:
                # It's already an absolute offer price
                offer_price = offer_premium_or_price

            calc = ExchangeRatioCalculator(
                acquirer_price=acquirer_price,
                target_price=target_price
            )

            analysis = calc.calculate_fixed_exchange_ratio(offer_price_per_share=offer_price)

            result = {"success": True, "data": analysis}
            print(json.dumps(result))

        else:
            result = {"success": False, "error": f"Unknown command: {command}"}
            print(json.dumps(result))
            sys.exit(1)

    except Exception as e:
        result = {"success": False, "error": str(e)}
        print(json.dumps(result))
        sys.exit(1)

if __name__ == '__main__':
    main()
